/* Pivot tables worked out again from their source as it is now (pivotfile.c reads and keeps their parts of an .xlsx).
 *
 * Nothing's changed before it's known that it can be done right. What a table is made of comes from its part of the file,
 * and what it's worked out from the first time is the copy of its source that the file has: that has to give the very cells
 * it shows. If it doesn't there's something about it that isn't known here, and it's left alone. Then the same is done with
 * the source as it is now, all of its cells are found before any's written, and its parts are written again: everything in
 * them that isn't about its cells stays as it was. All the tables that share a cache go together, as they do in Excel. */
#include "pivotjob.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int no(Job *j, const char *msg, const char *arg)
{
	if (!j->msg)
		j->msg = msg, snprintf(j->arg, sizeof j->arg, "%s", arg ? arg : "");
	return 0;
}

/* ---------- all of it ---------- */

static void job_free(Job *j)
{
	for (int i = 0; i < j->nt; i++)
		free(j->t[i].out.p);
	free(j->def.p), free(j->recs.p), heap_free(&j->h), free(j);
}

/* all that's to be known of a cache's tables before any of them is changed (msg: why it can't be done) */
static Job *plan(Book *b, int part)
{
	Job *j = calloc(1, sizeof *j);
	if (!j)
		abort();
	const Keep *k = &b->keep[part - 1];
	j->b = b, j->part = part;
	for (int i = 0; i < b->ntab; i++)
		for (int p = 0; p < b->tab[b->order[i]]->npivot; p++) {
			const Pivot *v = &b->tab[b->order[i]]->pivot[p];
			if (!v->source && b->keep[v->part - 1].need[1] == part && pivot_still(b, b->order[i], v) >= 0) {
				MORE(&j->h, j->t, j->nt);
				Node *n = tree(&j->h, &b->keep[v->part - 1], "pivotTableDefinition");
				const char *name = get(n, "name");
				j->t[j->nt++] = (Shown){.slot = b->order[i], .at = p, .part = v->part, .n = n, .name = name ? name : ""};
			}
		}
	if (!(j->n = tree(&j->h, k, "pivotCacheDefinition"))) {
		no(j, BROKEN, NULL);
		return j;
	}
	int ok = fields_in(j), nf = j->nf;
	for (int i = 0; i < j->nt && ok; i++)
		ok = shown_in(j, &j->t[i]);
	int need = 0;
	for (int i = 0; i < j->nt; i++)
		need |= !j->t[i].fresh;
	if (ok && need && k->need[1] && !get_on(j->n, "refreshOnLoad", 0))
		ok = records_in(j, &b->keep[k->need[1] - 1]), j->proved = ok;
	for (int i = 0; i < j->nt && ok; i++)
		if ((ok = prove(j, &j->t[i])))
			learn(j, &j->t[i]);
	ok = ok && source_find(j) && source_fields(j) && source_read(j);
	for (int i = 0; i < j->nt && ok; i++) {
		Shown *t = &j->t[i];
		Field *f = take(&j->h, (size_t)j->nf * sizeof *f);   /* (and the new fields, which it doesn't show) */
		memcpy(f, t->f, (size_t)nf * sizeof *f), t->f = f;
		if (!(ok = ready(j, t)))
			break;
		for (int q = 0; q < nf; q++)
			if (j->f[q].col >= 0)
				items_now(j, t, q);
		ok = work_out(j, t, &t->sums, 0) && every_shown(j, t, &t->sums);
		if (ok && !t->sums.n)
			ok = no(j, N_("Its filters leave nothing of what's in the source."), NULL);
		ok = ok && lay(j, t, &t->sums, 0, &t->now[0]) && lay(j, t, &t->sums, 1, &t->now[1]) && cells_of(j, t);
	}
	for (int i = 0; i < j->nt && ok; i++)
		ok = fits(j, &j->t[i]);
	if (ok) {
		for (int i = 0; i < j->nt; i++)
			table_out(j, &j->t[i], nf);
		cache_out(j);
	}
	return j;
}

static void apply(Job *j)   /* (within edit_begin) */
{
	Book *b = j->b;
	for (int i = 0; i < j->nt; i++) {   /* (all of them first: one may grow to where another one was) */
		const Shown *t = &j->t[i];
		for (int r = t->q.r0; r <= t->q.r1; r++)
			for (int c = t->q.c0; c <= t->q.c1; c++)
				if (!within(t->to, r, c))
					edit_cell(b, GC(t->slot, c), r, (Cell){0});
	}
	for (int i = 0; i < j->nt; i++) {
		const Shown *t = &j->t[i];
		int w = t->to.c1 - t->to.c0 + 1;
		for (int r = t->to.r0; r <= t->to.r1; r++)
			for (int c = t->to.c0; c <= t->to.c1; c++) {
				size_t k = (size_t)(r - t->to.r0) * (size_t)w + (size_t)(c - t->to.c0);
				if (t->mine[k])
					edit_cell(b, GC(t->slot, c), r, (Cell){t->cell[k], 0, t->st[k]});
			}
	}
	for (int i = 0; i < j->nt; i++) {
		Shown *t = &j->t[i];
		edit_pivots(b, t->slot);
		Pivot *v = &b->tab[t->slot]->pivot[t->at];
		v->q = v->first = t->to, v->known = 1, v->says = pivot_says(b, t->slot, t->to);
		edit_keep(b, t->part - 1, t->out.p, t->out.n), t->out.p = NULL;
	}
	edit_keep(b, j->part - 1, j->def.p, j->def.n), j->def.p = NULL;
	if (j->recs.p)
		edit_keep(b, b->keep[j->part - 1].need[1] - 1, j->recs.p, j->recs.n), j->recs.p = NULL;
}

static void told(const Job *j, Refreshed *r, int over)
{
	for (int i = 0; i < j->nt; i++) {
		const Shown *t = &j->t[i];
		if (over && !t->over)
			continue;
		char a[24], z[24], why[600] = "";
		Rect q = over ? t->to : j->b->tab[t->slot]->pivot[t->at].q;
		cell_name(a, sizeof a, q.r0, q.c0), cell_name(z, sizeof z, q.r1, q.c1);
		if (!over)
			snprintf(why, sizeof why, _(j->msg), j->arg);
		text_printf(&r->text, "%s    %.200s (%.100s!%s:%s)%s%s", r->text.n ? "\n" : "", t->name, j->b->tab[t->slot]->name, a, z, *why ? ": " : "", why);
	}
}

int pivot_at(const Book *b, int slot, int r, int c)
{
	const Tab *t = b->tab[slot];
	for (int i = 0; i < t->npivot; i++)
		if (!t->pivot[i].source && within(t->pivot[i].q, r, c))
			return i;
	return -1;
}

int pivots_here(const Book *b)
{
	for (int i = 0; i < b->ntab; i++)
		for (int k = 0; k < b->tab[b->order[i]]->npivot; k++)
			if (!b->tab[b->order[i]]->pivot[k].source && pivot_still(b, b->order[i], &b->tab[b->order[i]]->pivot[k]) >= 0)
				return 1;
	return 0;
}

static int touched_by(const Job *j, const Rect *done, const int *slot, int n)   /* (its source has cells that may have changed with those, or it'd go over them) */
{
	int hit = j->formulas;
	for (int i = 0; i < n; i++) {
		hit |= slot[i] == j->slot && meet(done[i], j->src);
		for (int k = 0; k < j->nt; k++)
			hit |= slot[i] == j->t[k].slot && meet(done[i], j->t[k].to);
	}
	return hit;
}

Refreshed pivots_refresh(Book *b, int slot, int at, int over)
{
	Refreshed r = {0};
	int n = 0, ndone = 0, *part = calloc((size_t)b->nkeep + 1, sizeof *part);
	Job **j = calloc((size_t)b->nkeep + 1, sizeof *j);
	Heap h = {0};
	Rect *done = NULL;
	int *where = NULL;
	if (!part || !j)
		abort();
	for (int i = 0; i < b->ntab; i++)
		for (int k = 0; k < b->tab[b->order[i]]->npivot; k++) {
			const Pivot *v = &b->tab[b->order[i]]->pivot[k];
			if (v->source || (at >= 0 && (b->order[i] != slot || k != at)))
				continue;
			int c = b->keep[v->part - 1].need[1], seen = c == 0;
			for (int q = 0; q < n; q++)
				seen |= part[q] == c;
			if (!seen)
				part[n++] = c;
		}
	for (int i = 0; i < n; i++) {
		j[i] = plan(b, part[i]);
		for (int k = 0; k < j[i]->nt && !j[i]->msg; k++)
			r.asks |= j[i]->t[k].over && !over;
	}
	if (r.asks) {   /* (nothing's done until it's been said) */
		for (int i = 0; i < n; i++)
			if (!j[i]->msg)
				told(j[i], &r, 1);
	} else {
		edit_begin(b, _("Refresh Pivot Table"));
		for (int i = 0; i < n; i++) {
			if (ndone && touched_by(j[i], done, where, ndone)) {   /* (worked out from another one, perhaps: again, now that's been) */
				book_recalc(b);
				job_free(j[i]), j[i] = plan(b, part[i]);
				for (int k = 0; k < j[i]->nt && !over; k++)
					if (j[i]->t[k].over)
						no(j[i], N_("There's something in the cells it would grow over."), NULL);
			}
			if (j[i]->msg) {
				told(j[i], &r, 0), r.left += j[i]->nt;
				continue;
			}
			apply(j[i]);
			for (int k = 0; k < j[i]->nt; k++)
				for (int q = 0; q < 2; q++) {
					MORE(&h, done, ndone), MORE(&h, where, ndone);
					done[ndone] = q ? j[i]->t[k].to : j[i]->t[k].q, where[ndone++] = j[i]->t[k].slot;
				}
			r.done += j[i]->nt;
		}
		edit_end(b);
	}
	for (int i = 0; i < n; i++)
		job_free(j[i]);
	free(j), free(part), heap_free(&h);
	return r;
}
