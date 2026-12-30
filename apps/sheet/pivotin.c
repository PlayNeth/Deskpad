/* Pivot tables' parts of the file read, and their source as it is now (pivotjob.h). */
#include "pivotjob.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* ---------- what a table's made of ---------- */

/* ---------- a cache's items ---------- */

uint64_t mix(uint64_t h, uint64_t v)
{
	h ^= v + 0x9e3779b97f4a7c15u, h *= 0xff51afd7ed558ccdu;
	return h ^ h >> 32;
}

static uint64_t key_of(Book *b, const Thing *t)
{
	union { double d; uint64_t u; } k = {.d = t->v.d == 0 ? 0 : t->v.d};
	return mix(t->kind, t->kind == KD_NUM || t->kind == KD_DATE ? k.u : t->kind == KD_STR ? val_folded(b, t->v.s) : t->kind ? t->v.s : 0);
}

static int same_thing(Book *b, const Thing *x, const Thing *y)
{
	return x->kind == y->kind && (x->kind == KD_NUM || x->kind == KD_DATE ? x->v.d == y->v.d : x->kind == KD_STR ? val_folded(b, x->v.s) == val_folded(b, y->v.s) : !x->kind || x->v.s == y->v.s);
}

static uint32_t *seek(Book *b, CacheField *f, const Thing *t, uint64_t key)
{
	uint32_t i = (uint32_t)key & (f->nslot - 1);
	while (f->slot[i] && (f->key[f->slot[i] - 1] != key || !same_thing(b, &f->v[f->slot[i] - 1], t)))
		i = (i + 1) & (f->nslot - 1);
	return (uint32_t *)&f->slot[i];
}

static int item_add(Job *j, CacheField *f, Thing t)   /* (the first of two alike is the one that's found) */
{
	uint64_t key = key_of(j->b, &t);
	MORE(&j->h, f->v, f->nv), MORE(&j->h, f->key, f->nv);
	f->v[f->nv] = t, f->key[f->nv] = key;
	if ((uint32_t)++f->nv * 2 > f->nslot) {
		f->nslot = f->nslot ? f->nslot * 2 : 64, f->slot = take(&j->h, f->nslot * sizeof *f->slot);
		for (int i = 0; i < f->nv - 1; i++) {
			uint32_t *s = seek(j->b, f, &f->v[i], f->key[i]);
			*s = *s ? *s : (uint32_t)i + 1;
		}
	}
	uint32_t *s = seek(j->b, f, &t, key);
	*s = *s ? *s : (uint32_t)f->nv;
	return f->nv - 1;
}

static int item_of(Job *j, CacheField *f, Thing t, int make)
{
	uint32_t *s = f->nslot ? seek(j->b, f, &t, key_of(j->b, &t)) : NULL;
	if (s && *s)
		return (int)*s - 1;
	if (t.kind == KD_NUM || t.kind == KD_DATE) {   /* (a number that's only been given a date's look since, or the other way round) */
		Thing o = {t.kind == KD_NUM ? KD_DATE : KD_NUM, t.v};
		s = f->nslot ? seek(j->b, f, &o, key_of(j->b, &o)) : NULL;
		if (s && *s && (int)*s <= f->nold)
			return (int)*s - 1;
	}
	return make ? item_add(j, f, t) : -1;
}

/* (Excel's days before March 1900 are one off, for the 29th of February it takes that year to have had) */
static double day_in(const Book *b, const char *v)
{
	double d = date_of(v);
	return b->date1904 != 0 ? d - b->date1904 : d >= 2 && d < 61 ? d - 1 : d;
}
void day_out(const Book *b, double d, char *out, size_t n)
{
	int y, m, k, hh, mm, ss;
	d = b->date1904 != 0 ? d + b->date1904 : d >= 1 && d < 60 ? d + 1 : d;
	date_parts(d, &y, &m, &k, &hh, &mm, &ss);
	snprintf(out, n, "%04d-%02d-%02dT%02d:%02d:%02d", y, m, k, hh, mm, ss);
}

static int thing_in(Book *b, const char *name, const char *v, Thing *t)   /* (<n v="5"/>. 0: it isn't one) */
{
	v = v ? v : "";
	if (!name || !*name || name[1])
		return 0;
	switch (*name) {
	case 'n': *t = (Thing){KD_NUM, val_num(strtod(v, NULL))}; return isfinite(t->v.d);
	case 'd': *t = (Thing){KD_DATE, val_num(day_in(b, v))}; return 1;
	case 's': *t = (Thing){KD_STR, val_str(b, v, strlen(v))}; return 1;
	case 'b': *t = (Thing){KD_BOOL, val_bool(*v == '1' || *v == 't')}; return 1;
	case 'e': *t = (Thing){KD_ERR, val_err(error_in(v))}; return 1;
	case 'm': *t = (Thing){KD_NONE, {0}}; return 1;
	default: return 0;
	}
}

void thing_out(const Book *b, Text *o, const Thing *t)
{
	char s[64];
	switch (t->kind) {
	case KD_NUM: add(o, "<n v=\""), add(o, num_text(t->v.d, s, sizeof s)); break;
	case KD_DATE: add(o, "<d v=\""), day_out(b, t->v.d, s, sizeof s), add(o, s); break;
	case KD_STR: add(o, "<s v=\""), text_xml(o, b->str[t->v.s], strlen(b->str[t->v.s])); break;
	case KD_BOOL: add(o, t->v.s ? "<b v=\"1" : "<b v=\"0"); break;
	case KD_ERR: add(o, "<e v=\""), add(o, error_text(t->v.s, 0)); break;
	default: add(o, "<m/>"); return;
	}
	add(o, "\"/>");
}

/* ---------- its parts, read ---------- */

int fields_in(Job *j)
{
	const Node *src = kid(j->n, "cacheSource"), *fs = kid(j->n, "cacheFields");
	if (!src || !fs)
		return no(j, BROKEN, NULL);
	const char *type = get(src, "type");
	if (!type || strcmp(type, "worksheet") || kid(j->n, "cacheHierarchies") || kid(j->n, "tupleCache") || get(kid(src, "worksheetSource"), "r:id"))
		return no(j, type && !strcmp(type, "consolidation") ? N_("It puts several ranges together.") : N_("Its data comes from outside this file."), NULL);
	if (kid(j->n, "calculatedItems") || kid(j->n, "calculatedMembers"))
		return no(j, N_("It has calculated fields or items."), NULL);
	for (Node *k = fs->kid; k; k = k->next)
		if (is(k, "cacheField")) {
			CacheField *f = (MORE(&j->h, j->f, j->nf), &j->f[j->nf++]);
			const char *nm = get(k, "name");
			char *s = nm ? xname_in(nm) : NULL;
			*f = (CacheField){.n = k, .col = -1, .name = s ? kept_text(&j->h, s, strlen(s)) : ""};
			free(s);
			if (get(k, "formula") || !get_on(k, "databaseField", 1))
				return no(j, kid(k, "fieldGroup") ? N_("It groups dates or numbers.") : N_("It has calculated fields or items."), NULL);
			if (kid(k, "fieldGroup"))
				return no(j, N_("It groups dates or numbers."), NULL);
			const Node *all = kid(k, "sharedItems");
			for (const Node *v = all ? all->kid : NULL; v; v = v->next) {
				Thing t;
				if (!v->name)
					continue;
				if (!thing_in(j->b, v->name, get(v, "v"), &t))
					return no(j, BROKEN, NULL);
				item_add(j, f, t);
			}
			f->nold = f->nv, f->listed = f->nv > 0;
		}
	return j->nf > 0 && j->nf <= COLS ? 1 : no(j, BROKEN, NULL);
}

static int axis_in(Job *j, Shown *t, int a)
{
	Axis *x = &t->ax[a];
	const Node *in = kid(t->n, a ? "colFields" : "rowFields");
	x->p = -1;
	for (const Node *k = in ? in->kid : NULL; k; k = k->next)
		if (is(k, "field")) {
			int f = get_num(k, "x", -1);
			if (x->n == DEEP - 1 || (f != VALUES && (f < 0 || f >= j->nf || t->f[f].axis != a + AX_ROW)) || (f == VALUES && (x->p >= 0 || (a && t->ax[0].p >= 0))))
				return no(j, BROKEN, NULL);
			for (int i = 0; i < x->n; i++)
				if (x->fld[i] == f)
					return no(j, BROKEN, NULL);
			if (f == VALUES)
				x->p = x->n;
			else
				j->f[f].wanted = 1;
			x->fld[x->n++] = f;
		}
	return 1;
}

static int items_in(Job *j, Shown *t, int i)   /* (a field's items, and how it's shown) */
{
	Field *f = &t->f[i];
	const Node *n = f->n, *all = kid(n, "items");
	const char *a = get(n, "axis"), *s = get(n, "sortType");
	f->axis = !a ? AX_NONE : !strcmp(a, "axisRow") ? AX_ROW : !strcmp(a, "axisCol") ? AX_COL : !strcmp(a, "axisPage") ? AX_PAGE : AX_NONE;
	f->compact = get_on(n, "compact", 1), f->outline = get_on(n, "outline", 1), f->top = get_on(n, "subtotalTop", 1), f->gap = get_on(n, "insertBlankRow", 0), f->every = get_on(n, "showAll", 1);
	f->sort = !s ? 0 : !strcmp(s, "ascending") ? 1 : !strcmp(s, "descending") ? 2 : 0, f->by = -1, f->new_shown = get_on(n, "includeNewItemsInFilter", 0);
	if (get_on(n, "autoShow", 0) || get_on(n, "measureFilter", 0))
		return no(j, N_("It has label, value or top 10 filters."), NULL);
	const Node *by = kid(n, "autoSortScope"), *area = kid(by, "pivotArea"), *refs = kid(area, "references"), *ref = kid(refs, "reference"), *x = kid(ref, "x");
	if (by && f->sort) {   /* (by its values: only by the totals of one data field) */
		const char *of = get(ref, "field");
		for (const Node *k = refs ? refs->kid : NULL; k; k = k->next)
			if (k->name && k != ref)
				x = NULL;
		if (!x || !of || strcmp(of, "4294967294") || (f->by = get_num(x, "v", 0)) < 0)
			return no(j, N_("It's sorted by the values of one of its rows or columns."), NULL);
	}
	const Node *ext = kid(n, "extLst");
	for (const Node *e = ext ? ext->kid : NULL; e; e = e->next)
		for (const Node *k = e->kid; k; k = k->next)
			if (k->name && !strcmp(xml_local(k->name), "pivotField")) {
				if (get_on(k, "ignore", 0))
					return no(j, ODDLY, NULL);
				f->fill |= get_on(k, "fillDownLabels", 0);
			}
	int nv = j->f[i].nv;
	f->place = take(&j->h, ((size_t)nv + 1) * sizeof *f->place), f->nplace = nv;
	for (int k = 0; k < nv; k++)
		f->place[k] = -1;
	for (Node *k = all ? all->kid : NULL; k; k = k->next) {
		if (!is(k, "item"))
			continue;
		const char *ty = get(k, "t");
		if (get_on(k, "f", 0))
			return no(j, N_("It has calculated fields or items."), NULL);
		if (ty && strcmp(ty, "data")) {
			int fn = !strcmp(ty, "default") ? FN_OWN : 0;
			while (fn < FNS && strcmp(fns[fn].item, ty))
				fn++;
			if ((fn == FNS && strcmp(ty, "default")) || f->nfn > FNS)
				return no(j, ODDLY, NULL);
			if (fn != FN_OWN || get_on(n, "defaultSubtotal", 1))
				f->fn[f->nfn++] = fn;
			continue;
		}
		int v = get_num(k, "x", -1);
		if (v < 0 || v >= nv || f->place[v] >= 0)
			return no(j, BROKEN, NULL);
		MORE(&j->h, f->it, f->nit);
		f->it[f->nit] = (Item){v, get_on(k, "h", 0), !get_on(k, "sd", 1), get(k, "n"), k}, f->place[v] = f->nit++;
		f->some_hid |= get_on(k, "h", 0);
	}
	if (f->axis && (!all || !f->nit) && nv)
		return no(j, BROKEN, NULL);
	for (int v = 0; v < nv && f->nit; v++)   /* (one that's nowhere: after the others) */
		if (f->place[v] < 0) {
			Node *k = node(&j->h, NULL, "item");
			set_num(&j->h, k, "x", v), MORE(&j->h, f->it, f->nit);
			f->it[f->nit] = (Item){v, 0, 0, NULL, k}, f->place[v] = f->nit++;
		}
	if (!f->axis && f->some_hid)   /* (what a slicer leaves out looks so; but so may what was hidden before the field was taken off) */
		return no(j, N_("It's filtered by a field it doesn't show, with a slicer perhaps."), NULL);
	j->f[i].wanted |= f->some_hid;
	return 1;
}

static int data_in(Job *j, Shown *t)
{
	const Node *in = kid(t->n, "dataFields");
	for (const Node *k = in ? in->kid : NULL; k; k = k->next) {
		if (!is(k, "dataField"))
			continue;
		Data d = {get_num(k, "fld", -1), FN_SUM, get(k, "name")};
		const char *s = get(k, "subtotal"), *as = get(k, "showDataAs");
		if (d.fld < 0 || d.fld >= j->nf || t->nd >= 1000)
			return no(j, BROKEN, NULL);
		d.name = d.name ? d.name : j->f[d.fld].name;
		while (s && d.fn < FNS && strcmp(fns[d.fn].data, s))
			d.fn++;
		if (d.fn == FNS)
			return no(j, ODDLY, NULL);
		int odd = as && strcmp(as, "normal");
		const Node *ext = kid(k, "extLst");
		for (const Node *e = ext ? ext->kid : NULL; e; e = e->next)
			for (const Node *q = e->kid; q; q = q->next)
				odd |= q->name && get(q, "pivotShowAs") != NULL;
		if (odd)
			return no(j, N_("It shows values as percentages, differences or the like."), NULL);
		MORE(&j->h, t->data, t->nd);
		t->data[t->nd++] = d, j->f[d.fld].summed = 1;
	}
	if (!t->nd)
		return no(j, N_("It has no values."), NULL);
	return t->nd > 1 && t->ax[0].p < 0 && t->ax[1].p < 0 ? no(j, BROKEN, NULL) : 1;
}

/* (the column each level's labels are in: a compact field's are in the one before's) */
int columns_of(Shown *t)
{
	Axis *x = &t->ax[0];
	for (int l = 1; l < x->n; l++) {
		int f = x->fld[l - 1], in = f == VALUES ? get_on(t->n, "compactData", 1) && get_on(t->n, "outlineData", 0) : t->f[f].compact && t->f[f].outline;
		x->col[l] = x->col[l - 1] + !(in && !t->flat);
	}
	return x->n ? x->col[x->n - 1] + 1 : 0;
}

int shown_in(Job *j, Shown *t)
{
	const Pivot *v = &j->b->tab[t->slot]->pivot[t->at];
	if (!t->n)
		return no(j, BROKEN, NULL);
	t->q = v->q, t->fresh = v->known;
	if (v->q.r1 - v->q.r0 != v->first.r1 - v->first.r0 || v->q.c1 - v->q.c0 != v->first.c1 - v->first.c0)
		return no(j, N_("Rows or columns were put into it, or taken out."), NULL);
	const Node *loc = kid(t->n, "location"), *fs = kid(t->n, "pivotFields"), *fl = kid(t->n, "filters");
	for (const Node *k = fl ? fl->kid : NULL; k; k = k->next)
		if (k->name)
			return no(j, N_("It has label, value or top 10 filters."), NULL);
	if (!loc || !fs)
		return no(j, BROKEN, NULL);
	if (get_on(t->n, "mergeItem", 0) || get_on(t->n, "subtotalHiddenItems", 0))
		return no(j, ODDLY, NULL);
	t->f = take(&j->h, (size_t)j->nf * sizeof *t->f);
	int n = 0;
	for (Node *k = fs->kid; k; k = k->next)
		if (is(k, "pivotField")) {
			if (n == j->nf)
				return no(j, BROKEN, NULL);
			t->f[n].n = k;
			if (!items_in(j, t, n++))
				return 0;
		}
	if (n != j->nf)
		return no(j, BROKEN, NULL);
	if (!axis_in(j, t, 0) || !axis_in(j, t, 1) || !data_in(j, t))
		return 0;
	const Node *pages = kid(t->n, "pageFields");
	for (Node *k = pages ? pages->kid : NULL; k; k = k->next)
		if (is(k, "pageField")) {
			int f = get_num(k, "fld", -1), i = get_num(k, "item", -1);
			if (f < 0 || f >= j->nf || t->f[f].axis != AX_PAGE || i >= t->f[f].nit || i < -1)
				return no(j, BROKEN, NULL);
			MORE(&j->h, t->page, t->npage);
			t->page[t->npage++] = (Chosen){f, i < 0 ? -1 : t->f[f].it[i].x, k};
			j->f[f].wanted |= i >= 0;
		}
	for (int i = 0; i < j->nf; i++)
		if (t->f[i].by >= t->nd)
			return no(j, BROKEN, NULL);
	for (int a = 0; a < 2; a++)   /* (what's asked for of an axis' last field goes at its end, item by item) */
		for (int i = 0, last = t->ax[a].n - 1 - (t->ax[a].n && t->ax[a].p == t->ax[a].n - 1); i <= last; i++) {
			const Field *f = t->ax[a].fld[i] == VALUES ? NULL : &t->f[t->ax[a].fld[i]];
			for (int k = 0; f && k < f->nfn; k++)
				if (f->fn[k] != FN_OWN && (i == last || t->nd > 1))
					return no(j, ODDLY, NULL);
		}
	int others[2] = {0, 0};
	for (int a = 0; a < 2; a++)
		for (int i = 0; i < t->ax[a].n; i++)
			for (int k = 0; t->ax[a].fld[i] != VALUES && k < t->f[t->ax[a].fld[i]].nfn; k++)
				others[a] |= t->f[t->ax[a].fld[i]].fn[k] != FN_OWN;
	if (others[0] && others[1])   /* (which of the two goes where they meet?) */
		return no(j, ODDLY, NULL);
	t->head = get_num(loc, "firstDataRow", -1), t->labels = get_num(loc, "firstDataCol", -1);
	int rows = t->q.r1 - t->q.r0 + 1, cols = t->q.c1 - t->q.c0 + 1, L = t->ax[1].n;
	if (t->head < 0 || t->head >= rows || t->labels < 0 || t->labels >= cols || t->labels > DEEP || (L ? t->head != L && t->head != L + 1 : t->head < 1 || t->head > 2))
		return no(j, ODDLY, NULL);
	if (t->ax[0].n && columns_of(t) != t->labels) {   /* (LibreOffice says "outline" of fields that aren't) */
		t->flat = 1;
		if (columns_of(t) != t->labels)
			return no(j, ODDLY, NULL);
	}
	if (!t->ax[0].n && t->labels > 1)
		return no(j, ODDLY, NULL);
	const char *none = get_on(t->n, "showMissing", 1) ? get(t->n, "missingCaption") : NULL;
	if (none && *none) {
		char *e;
		double d = strtod(none, &e);
		t->none = *e || !isfinite(d) ? val_str(j->b, none, strlen(none)) : val_num(d);
	}
	t->error = get_on(t->n, "showError", 0) ? get(t->n, "errorCaption") : NULL;
	t->error = get_on(t->n, "showError", 0) && !t->error ? "" : t->error;
	return 1;
}

/* the copy of the source that the file has */
int records_in(Job *j, const Keep *k)
{
	XmlMem m = {(const char *)k->data, k->n};
	Xml x;
	int e, f = -1, depth = 0, bad = 0, cap = 0;
	if (xml_open(&x, xml_from_mem, &m) != 0)
		return no(j, BROKEN, NULL);
	while (!bad && (e = xml_next(&x)) > 0) {
		if (e == XML_TEXT)
			continue;
		if (e == XML_END) {
			bad = --depth < 0;
			if (depth == 1 && f >= 0) {   /* (those it doesn't have: empty) */
				for (; f < j->nf; f++)
					if (j->f[f].wanted)
						bad = 1;
				f = -1;
			}
			continue;
		}
		if (++depth == 2 && !strcmp(x.name, "r")) {
			if (j->nwas == cap) {
				int room = cap ? cap * 2 : 256;
				for (int i = 0; i < j->nf; i++) {
					CacheField *c = &j->f[i];
					if (c->wanted)
						c->was = memcpy(take(&j->h, (size_t)room * sizeof *c->was), c->was ? c->was : (int[1]){0}, (size_t)cap * sizeof *c->was);
					if (c->summed)
						c->was_v = memcpy(take(&j->h, (size_t)room * sizeof *c->was_v), c->was_v ? c->was_v : (Val[1]){{0}}, (size_t)cap * sizeof *c->was_v);
				}
				cap = room;
			}
			j->nwas++, f = 0;
		} else if (depth == 3 && f >= 0) {
			if ((bad = f >= j->nf))
				break;
			CacheField *c = &j->f[f++];
			if (!c->wanted && !c->summed)
				continue;
			Thing t = {0};
			int at = -1;
			const char *v = xml_attr(&x, "v");
			if (!strcmp(x.name, "x")) {
				at = v ? atoi(v) : -1;
				if ((bad = at < 0 || at >= c->nold))
					break;
				t = c->v[at];
			} else if ((bad = !thing_in(j->b, x.name, v, &t)))
				break;
			if (c->wanted && at < 0 && (at = item_of(j, c, t, 0)) < 0)
				bad = 1;
			if (c->wanted)
				c->was[j->nwas - 1] = at;
			if (c->summed)
				c->was_v[j->nwas - 1] = t.v;
		}
	}
	xml_close(&x);
	return bad || e < 0 || depth ? no(j, BROKEN, NULL) : 1;
}

/* ---------- the source ---------- */

int source_find(Job *j)
{
	Book *b = j->b;
	const Node *s = kid(kid(j->n, "cacheSource"), "worksheetSource");
	const char *name = get(s, "name"), *sheet = get(s, "sheet"), *ref = get(s, "ref");
	int in = sheet ? book_find_tab(b, sheet, strlen(sheet)) : -1;
	j->slot = -1;
	for (int i = 0; !name && i < b->ntab; i++) {   /* (its place has moved with its cells) */
		const Tab *t = b->tab[b->order[i]];
		for (int k = 0; k < t->npivot; k++)
			if (t->pivot[k].source && t->pivot[k].part == j->part)
				j->slot = b->order[i], j->src = t->pivot[k].q;
	}
	if (name) {
		const Table *t = table_named(b, name, strlen(name), &j->slot);
		if (t && !t->head)
			return no(j, N_("Its source, %s, has no headings."), name);
		if (t)
			j->src = t->q, j->src.r1 -= t->total;
		else if (!place_parse(b, name, GC(in >= 0 ? in : b->order[0], 0), D_XLSX, &j->slot, &j->src)) {
			int there = 0;
			for (int i = 0; i < b->nname; i++)
				there |= !strcasecmp(b->name[i].name, name);
			return no(j, there ? N_("Its source, %s, isn't just a range of cells.") : N_("Its source, %s, isn't in this file any more."), name);
		}
	}
	if (j->slot < 0 || !b->tab[j->slot] || j->src.r1 < j->src.r0 || j->src.c1 < j->src.c0)
		return no(j, N_("Its source, %s, isn't in this file any more."), name ? name : sheet ? sheet : ref);
	int last = b->tab[j->slot]->maxrow;
	if (j->src.r1 > last + 1)   /* (whole columns: one empty row stands for all of those) */
		j->src.r1 = last + 1 > j->src.r0 ? last + 1 : j->src.r0;
	return 1;
}

static void plain_name(char *s)   /* (lines in a heading, however they're written) */
{
	for (; *s; s++)
		*s = *s == '\n' || *s == '\r' || *s == '\t' ? ' ' : *s;
}

const char *field_said(const Node *n)
{
	return is(n, "reference") || is(n, "pivotArea") ? "field" : is(n, "field") ? "x" : is(n, "pageField") || is(n, "dataField") ? "fld" : NULL;
}
static int says_field(const Node *n, int f, int depth)
{
	const char *k = field_said(n);
	int so = k && get(n, k) && get_num(n, k, -1) == f;
	for (const Node *q = n->kid; q && depth < DEEP && !so; q = q->next)
		so = q->name && says_field(q, f, depth + 1);
	return so;
}

/* which column each field's in now: by its name. Columns that are new are fields too */
int source_fields(Job *j)
{
	Book *b = j->b;
	int w = j->src.c1 - j->src.c0 + 1, nf = j->nf;
	char **name = take(&j->h, (size_t)w * sizeof *name), s[1024], *as = NULL;
	uint32_t *id = take(&j->h, (size_t)w * sizeof *id), *fid = take(&j->h, (size_t)nf * sizeof *fid);
	int *of = take(&j->h, (size_t)w * sizeof *of), *again = take(&j->h, (size_t)w * sizeof *again);
	for (int c = 0; c < w; c++) {
		Cell k = book_get(b, GC(j->slot, j->src.c0 + c), j->src.r0);
		int n = k.v.t ? fmt_value(b, k.v, b->fmt[b->style[k.st].fmt], s, sizeof s - 12, NULL) : 0;
		if (!n)
			return no(j, N_("One of its source's headings is empty."), NULL);
		plain_name(s);
		size_t l = strlen(s);
		for (int first = -1, i = 0; i < c;) {   /* (two alike: the second's "Price2") */
			id[c] = val_folded(b, book_intern(b, s, strlen(s)));
			for (i = 0; i < c && id[i] != id[c]; i++)
				;
			if (i < c)
				first = first < 0 ? i : first, snprintf(s + l, 12, "%d", again[first]++ + 2);
		}
		id[c] = val_folded(b, book_intern(b, s, strlen(s)));
		name[c] = kept_text(&j->h, s, strlen(s)), of[c] = -1;
	}
	for (int i = 0; i < nf; i++) {
		as = kept_text(&j->h, j->f[i].name, strlen(j->f[i].name)), plain_name(as);
		fid[i] = val_folded(b, book_intern(b, as, strlen(as)));
		for (int c = 0; c < w && j->f[i].col < 0; c++)
			if (id[c] == fid[i] && of[c] < 0)
				j->f[i].col = c, of[c] = i;
	}
	j->to = take(&j->h, (size_t)nf * sizeof *j->to), j->nto = nf;
	for (int i = 0; i < nf; i++) {
		CacheField *f = &j->f[i];
		int used = f->wanted || f->summed;
		for (int t = 0; t < j->nt; t++)
			used |= j->t[t].f[i].axis != AX_NONE || (f->col < 0 && says_field(j->t[t].n, i, 0));
		if (f->col < 0 && used)
			return no(j, N_("Its source has no column called \"%s\" any more."), f->name);
		if (f->col < 0 && i < w && of[i] < 0)   /* (one it doesn't show, called something else) */
			f->col = i, of[i] = i, f->name = name[i], set(&j->h, f->n, "name", name[i]);
		j->to[i] = f->col, j->moved |= f->col != i;
	}
	CacheField *n = NULL;
	for (int c = 0; c < w; c++)
		if (of[c] < 0) {
			char t[32] = "0";
			Node *k = node(&j->h, NULL, "cacheField");
			set(&j->h, k, "name", name[c]), set(&j->h, k, "numFmtId", t), node(&j->h, k, "sharedItems");
			n = take(&j->h, ((size_t)j->nf + 1) * sizeof *n);
			memcpy(n, j->f, (size_t)j->nf * sizeof *n);
			n[j->nf] = (CacheField){.n = k, .name = name[c], .col = c}, j->f = n, j->nf++;
		}
	return 1;
}

static int is_day(Job *j, Days *d, Cell k)
{
	const Book *b = j->b;
	if (!d->of)
		d->n = b->nstyle, d->of = take(&j->h, (size_t)d->n);
	if (!d->of[k.st])
		d->of[k.st] = fmt_is_date(b->fmt[b->style[k.st].fmt]) ? 2 : 1;
	double v = k.v.d + b->date1904;
	return d->of[k.st] == 2 && v >= 0 && v < 2958466;
}

Thing thing_at(Job *j, Days *d, int c, int r)
{
	Cell k = book_get(j->b, GC(j->slot, j->src.c0 + c), j->src.r0 + 1 + r);
	j->formulas |= k.f != 0;
	if (k.v.t == T_NUM && is_day(j, d, k))   /* (to the second, as it's written) */
		return (Thing){KD_DATE, val_num(floor(k.v.d * 86400 + 0.5) / 86400)};
	return (Thing){k.v.t == T_NUM ? KD_NUM : k.v.t == T_STR ? KD_STR : k.v.t == T_BOOL ? KD_BOOL : k.v.t == T_ERR ? KD_ERR : KD_NONE, k.v};
}

int source_read(Job *j)
{
	Days days = {0};
	j->nnow = j->src.r1 - j->src.r0;
	if (j->nnow < 1)
		return no(j, N_("Its source has no rows."), NULL);
	for (int i = 0; i < j->nf; i++) {
		CacheField *f = &j->f[i];
		int its = 0, words = 0;
		for (int t = 0; t < j->nt && f->nold; t++)   /* (those that are new have none) */
			its |= j->t[t].f[i].nit > 0;
		for (int k = 0; k < f->nold; k++)
			words |= f->v[k].kind != KD_NUM && f->v[k].kind != KD_DATE;
		f->listed = f->wanted || its || (f->listed && words);   /* (numbers no table lists: each row just has its own, as Excel does it) */
		if (f->col < 0)
			continue;
		f->now = f->listed ? take(&j->h, (size_t)j->nnow * sizeof *f->now) : NULL;
		f->now_v = f->summed ? take(&j->h, (size_t)j->nnow * sizeof *f->now_v) : NULL;
		Thing was = {0};
		int at = -1;
		for (int r = 0; r < j->nnow; r++) {
			Thing t = thing_at(j, &days, f->col, r);
			Cell k = t.kind == KD_DATE ? book_get(j->b, GC(j->slot, j->src.c0 + f->col), j->src.r0 + 1 + r) : (Cell){0};
			if (t.kind == KD_DATE && !f->day_fmt)
				f->day_fmt = j->b->style[k.st].fmt;
			if (f->now_v)
				f->now_v[r] = t.kind == KD_DATE ? k.v : t.v;
			if (f->now) {
				if (at < 0 || memcmp(&t, &was, sizeof t))
					at = item_of(j, f, t, 1), was = t;
				f->now[r] = at;
			}
		}
		f->here = take(&j->h, (size_t)f->nv + 1);
		for (int r = 0; f->now && r < j->nnow; r++)
			f->here[f->now[r]] = 1;
	}
	return 1;
}
