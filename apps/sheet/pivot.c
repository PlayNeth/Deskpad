/* Pivot tables worked out again from their source as it is now (pivotfile.c reads and keeps their parts of an .xlsx).
 *
 * Nothing's changed before it's known that it can be done right. What a table is made of comes from its part of the file,
 * and what it's worked out from the first time is the copy of its source that the file has: that has to give the very cells
 * it shows. If it doesn't there's something about it that isn't known here, and it's left alone. Then the same is done with
 * the source as it is now, all of its cells are found before any's written, and its parts are written again: everything in
 * them that isn't about its cells stays as it was. All the tables that share a cache go together, as they do in Excel. */
#include "../../common/i18n.h"
#include "files.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <langinfo.h>
#include <time.h>

/* ---------- memory, all of it given back at once ---------- */

typedef struct Chunk { struct Chunk *next; size_t n, cap; } Chunk;
typedef struct { Chunk *c; } Heap;

static void *take(Heap *h, size_t n)   /* (zeros) */
{
	n = (n + 15) & ~(size_t)15;
	if (!h->c || h->c->cap - h->c->n < n) {
		size_t cap = n > 65536 ? n : 65536;
		Chunk *c = calloc(1, sizeof *c + 16 + cap);
		if (!c)
			abort();
		c->cap = cap;
		if (h->c && n > 65536)   /* (one of its own: what's left of the other goes on being used) */
			c->next = h->c->next, h->c->next = c, c->n = cap;
		else
			c->next = h->c, h->c = c;
		if (c->n)
			return (char *)c + ((sizeof *c + 15) & ~(size_t)15);
	}
	void *p = (char *)h->c + ((sizeof *h->c + 15) & ~(size_t)15) + h->c->n;
	h->c->n += n;
	return p;
}

static void heap_free(Heap *h)
{
	for (Chunk *c = h->c, *n; c; c = n)
		n = c->next, free(c);
	h->c = NULL;
}

static void *more(Heap *h, void *p, size_t n, size_t size)   /* (room for one more than the n it has: twice as many, each time they're full) */
{
	if (n & (n - 1))
		return p;
	void *q = take(h, (n ? n * 2 : 1) * size);
	if (n)
		memcpy(q, p, n * size);
	return q;
}
#define MORE(h, p, n) ((p) = more(h, p, (size_t)(n), sizeof *(p)))

static char *kept_text(Heap *h, const char *s, size_t n) { return memcpy(take(h, n + 1), s, n); }

/* ---------- a part of the file as a tree: read, changed here and there, and written ---------- */

typedef struct Attr { struct Attr *next; const char *k, *v; } Attr;
typedef struct Node {
	const char *name;          /* (NULL: it's text) */
	const char *text;          /* (or what's in it, ready to be written, instead of kid) */
	size_t ntext;
	Attr *at;
	struct Node *kid, *last, *next;
} Node;

typedef struct { const char *p; size_t n; } Mem;
static size_t mem_read(void *arg, char *buf, size_t n)
{
	Mem *m = arg;
	n = n < m->n ? n : m->n;
	memcpy(buf, m->p, n);
	m->p += n, m->n -= n;
	return n;
}

static Node *node(Heap *h, Node *in, const char *name)
{
	Node *n = take(h, sizeof *n);
	n->name = name;
	if (in)
		in->last = in->kid ? (in->last->next = n) : (in->kid = n);
	return n;
}

static void set(Heap *h, Node *n, const char *k, const char *v)   /* (v NULL: it goes) */
{
	Attr **p = &n->at;
	while (*p && strcmp((*p)->k, k))
		p = &(*p)->next;
	if (!v) {
		if (*p)
			*p = (*p)->next;
		return;
	}
	if (!*p)
		*p = take(h, sizeof **p), (*p)->k = k;
	(*p)->v = kept_text(h, v, strlen(v));
}
static void set_num(Heap *h, Node *n, const char *k, long v)
{
	char t[24];
	snprintf(t, sizeof t, "%ld", v), set(h, n, k, t);
}

static const char *get(const Node *n, const char *k)
{
	for (const Attr *a = n ? n->at : NULL; a; a = a->next)
		if (!strcmp(a->k, k))
			return a->v;
	return NULL;
}
static int get_num(const Node *n, const char *k, int none)
{
	const char *v = get(n, k);
	char *e;
	long l = v ? strtol(v, &e, 10) : none;
	return !v ? none : e == v || l < -1000000000 || l > 2000000000 ? -1000000000 : (int)l;   /* (none that anything has) */
}
static int get_on(const Node *n, const char *k, int none)
{
	const char *v = get(n, k);
	return !v ? none : *v == '1' || *v == 't';
}

static int is(const Node *n, const char *name) { return n->name && !strcmp(n->name, name); }
static Node *kid(const Node *n, const char *name)
{
	Node *k = n ? n->kid : NULL;
	while (k && !is(k, name))
		k = k->next;
	return k;
}

enum { DEEP = 64 };
static Node *tree(Heap *h, const Keep *f, const char *name)   /* (NULL: it's broken) */
{
	Node *at[DEEP], *root = NULL;
	int n = 0, k;
	Mem m = {(const char *)f->data, f->n};
	Xml x;
	if (xml_open(&x, mem_read, &m) != 0)
		return NULL;
	while ((k = xml_next(&x)) > 0) {
		if (k == XML_START) {
			if (n == DEEP || (!n && root) || x.nat == XML_ATTRS)
				break;
			Node *q = node(h, n ? at[n - 1] : NULL, kept_text(h, x.name, strlen(x.name)));
			Attr **p = &q->at;
			for (int i = 0; i < x.nat; i++, p = &(*p)->next)
				*p = take(h, sizeof **p), (*p)->k = kept_text(h, x.at[i].k, strlen(x.at[i].k)), (*p)->v = kept_text(h, x.at[i].v, strlen(x.at[i].v));
			root = root ? root : q, at[n++] = q;
		} else if (k == XML_END) {
			if (!n || strcmp(at[n - 1]->name, x.name))
				break;
			n--;
		} else if (n) {
			Node *q = node(h, at[n - 1], NULL);
			q->text = kept_text(h, x.text, x.ntext), q->ntext = x.ntext;
		}
	}
	xml_close(&x);
	return k == XML_DONE && !n && root && is(root, name) ? root : NULL;
}

static void add(Text *t, const char *s) { text_add(t, s, strlen(s)); }

static void put_node(Text *o, const Node *n)
{
	if (!n->name) {
		text_xml(o, n->text, n->ntext);
		return;
	}
	add(o, "<"), add(o, n->name);
	for (const Attr *a = n->at; a; a = a->next)
		add(o, " "), add(o, a->k), add(o, "=\""), text_xml(o, a->v, strlen(a->v)), add(o, "\"");
	if (!n->kid && !n->text) {
		add(o, "/>");
		return;
	}
	add(o, ">");
	if (n->text)
		text_add(o, n->text, n->ntext);
	for (const Node *k = n->text ? NULL : n->kid; k; k = k->next)
		put_node(o, k);
	add(o, "</"), add(o, n->name), add(o, ">");
}

static const char xml_head[] = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";

static void add_num(Text *t, unsigned v)   /* (hundreds of thousands of them: text_printf would take most of the time) */
{
	char b[12], *p = b + sizeof b;
	do
		*--p = (char)('0' + v % 10);
	while (v /= 10);
	text_add(t, p, (size_t)(b + sizeof b - p));
}

/* ---------- what a table's made of ---------- */

enum { KD_NONE, KD_NUM, KD_DATE, KD_STR, KD_BOOL, KD_ERR };
typedef struct { uint8_t kind; Val v; } Thing;               /* (a value as a cache has it) */

enum { FN_SUM, FN_COUNT, FN_AVG, FN_MAX, FN_MIN, FN_PROD, FN_NUMS, FN_SD, FN_SDP, FN_VAR, FN_VARP, FNS, FN_OWN = FNS, FN_BAD };
/* (as a data field says it; as an item, or a line, does; and in a subtotal's label) */
static const struct { const char *data, *item, *label; } fns[FNS] = {{"sum", "sum", N_("Sum")}, {"count", "countA", N_("Count")}, {"average", "avg", N_("Average")}, {"max", "max", N_("Maximum")}, {"min", "min", N_("Minimum")},
	{"product", "product", "Product"}, {"countNums", "count", N_("Count")}, {"stdDev", "stdDev", "StdDev"}, {"stdDevp", "stdDevP", "StdDevp"}, {"var", "var", "Var"}, {"varp", "varP", "Varp"}};

typedef struct {
	Node *n;                   /* (its cacheField) */
	const char *name;
	Thing *v;                  /* (its items: those the file has, then those that are new) */
	uint64_t *key;
	int nv, nold;
	int *slot; uint32_t nslot; /* (which item a value is) */
	int col;                   /* (its column in the source, -1: gone) */
	int listed;                /* (its values are written as items' numbers) */
	int wanted, summed;        /* (a table has it on an axis, or filters by it; or works out its values) */
	int *was, *now;            /* (each row's item) */
	Val *was_v, *now_v;        /* (each row's value) */
	uint8_t *here;             /* (the items there are now) */
	uint16_t day_fmt;          /* (the number format its dates have) */
} CacheField;

typedef struct { int x, hid, shut; const char *cap; Node *n; } Item;   /* (x: which of its field's) */
typedef struct {
	Node *n;
	int axis;                  /* (AX_...) */
	Item *it; int nit;
	int *place, nplace;        /* (where each of the cache's items is among those) */
	int fn[FNS + 1], nfn;      /* (its subtotals) */
	int compact, outline, top, gap, fill, every, sort, by, some_hid, new_shown;
} Field;
enum { AX_NONE, AX_ROW, AX_COL, AX_PAGE };
enum { VALUES = -2 };

typedef struct { int n, fld[DEEP], p, col[DEEP]; } Axis;      /* (its fields; p: which of them is the values', -1 none; col: the column each has its labels in) */
typedef struct { int fld, fn; const char *name; } Data;
typedef struct { int fld, x; Node *n; } Chosen;               /* (a page field, and the item chosen: -1 all) */

typedef struct { int up, x, lv, n, first; uint64_t h; } Branch;
typedef struct { Branch *v; int n, *slot; uint32_t nslot; int *kid; } Tree;   /* (the items there are on an axis, within one another; 0: all of it) */
typedef struct { uint32_t n, all, err; double lo, hi; long double sum, prod, m2; } Tally;
typedef struct { Tree t[2]; uint64_t *key; Tally *v; int n, nd, spread, prod; int *slot; uint32_t nslot; } Sums;   /* (t: rows, columns; v: nd of them for each pair of branches) */

/* one of the table's lines, a row or a column. from: the first level whose label it has; dep: how many levels it's in;
   d: which data field, -1 when it's not for one alone; vals: it has values */
typedef struct { uint8_t t, fn, vals, from, dep; int d, b; uint64_t key; } Line;
enum { L_ITEM, L_SUB, L_GRAND, L_BLANK };
typedef struct { Line *v; int n; } Lines;

typedef struct {
	int slot, at, part;        /* (its sheet; which of that's pivot tables; its part) */
	Node *n;
	const char *name;
	Field *f;
	Axis ax[2];                /* (rows, columns) */
	Data *data; int nd;
	Chosen *page; int npage;
	Rect q, to;                /* (its cells now, and as they'll be) */
	int head, labels;          /* (rows on top, columns at the left, that aren't values) */
	int flat, bare[2], fresh;  /* (flat: no field's outlined, whatever it says; bare: nor has it a total at an axis' end; fresh: what it shows isn't known to be from the cache) */
	Lines was[2], now[2];
	Sums old, sums;
	int *like[2];              /* (for each new line the old one it's to look like, -1 none) */
	Val none;                  /* (what's in a cell without values) */
	const char *error;
	char *blank, *total[2], *sub[FN_OWN + 1][2][2];   /* (its words, before and after an item's name; [1]: where a data field's name comes after them) */
	int typed;                 /* (numbers among its labels are texts) */
	uint16_t look[2][DEEP][2]; /* (the looks of each level's labels; [1]: of those that are dates) */
	int over;                  /* (it grows over cells with something in them) */
	Val *cell; uint16_t *st; uint8_t *mine;   /* (its new cells; mine: 0 those that stay as they are) */
	Text out;
} Shown;

typedef struct {
	Book *b;
	Heap h;
	const char *msg;
	char arg[200];
	int part;                  /* (the cache's) */
	Node *n;
	CacheField *f; int nf;
	Shown *t; int nt;
	int slot; Rect src;        /* (the source) */
	int nwas, nnow, proved;
	int formulas;              /* (the source has some) */
	int moved, *to, nto;       /* (its columns have: where each of the file's fields has gone) */
	Text def, recs;
} Job;

static int no(Job *j, const char *msg, const char *arg)
{
	if (!j->msg)
		j->msg = msg, snprintf(j->arg, sizeof j->arg, "%s", arg ? arg : "");
	return 0;
}

#define BROKEN N_("Its part of the file is damaged.")
#define ODDLY N_("It's laid out in a way Deskpad Sheet doesn't know.")
#define UNPROVED N_("What it shows now can't be worked out in the same way.")
#define TOO_BIG N_("It's too big.")

/* ---------- a cache's items ---------- */

static uint64_t mix(uint64_t h, uint64_t v)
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
static void day_out(const Book *b, double d, char *out, size_t n)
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

static void thing_out(const Book *b, Text *o, const Thing *t)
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

static int fields_in(Job *j)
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
static int columns_of(Shown *t)
{
	Axis *x = &t->ax[0];
	for (int l = 1; l < x->n; l++) {
		int f = x->fld[l - 1], in = f == VALUES ? get_on(t->n, "compactData", 1) && get_on(t->n, "outlineData", 0) : t->f[f].compact && t->f[f].outline;
		x->col[l] = x->col[l - 1] + !(in && !t->flat);
	}
	return x->n ? x->col[x->n - 1] + 1 : 0;
}

static int shown_in(Job *j, Shown *t)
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
static int records_in(Job *j, const Keep *k)
{
	Mem m = {(const char *)k->data, k->n};
	Xml x;
	int e, f = -1, depth = 0, bad = 0, cap = 0;
	if (xml_open(&x, mem_read, &m) != 0)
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

static int source_find(Job *j)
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

static const char *field_said(const Node *n)   /* (what of it is a field's place; NULL: nothing) */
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
static int source_fields(Job *j)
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

typedef struct { uint8_t *of; int n; } Days;   /* (which looks are a date's: 1 not, 2 so) */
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

static Thing thing_at(Job *j, Days *d, int c, int r)
{
	Cell k = book_get(j->b, GC(j->slot, j->src.c0 + c), j->src.r0 + 1 + r);
	j->formulas |= k.f != 0;
	if (k.v.t == T_NUM && is_day(j, d, k))   /* (to the second, as it's written) */
		return (Thing){KD_DATE, val_num(floor(k.v.d * 86400 + 0.5) / 86400)};
	return (Thing){k.v.t == T_NUM ? KD_NUM : k.v.t == T_STR ? KD_STR : k.v.t == T_BOOL ? KD_BOOL : k.v.t == T_ERR ? KD_ERR : KD_NONE, k.v};
}

static int source_read(Job *j)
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
static int work_out(Job *j, Shown *t, Sums *s, int old)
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
static void path_of(const Axis *x, const Tree *t, const Line *l, int *out)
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

static int lay(Job *j, const Shown *t, Sums *s, int a, Lines *to)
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

typedef struct { uint64_t key; int at; } Key;
static int by_key(const void *a, const void *b)
{
	const Key *x = a, *y = b;
	return x->key != y->key ? x->key < y->key ? -1 : 1 : x->at - y->at;
}
static Key *keys(Job *j, const Lines *l)
{
	Key *k = take(&j->h, ((size_t)l->n + 1) * sizeof *k);
	for (int i = 0; i < l->n; i++)
		k[i] = (Key){l->v[i].key, i};
	qsort(k, (size_t)l->n, sizeof *k, by_key);
	return k;
}

/* ---------- what it shows now, against what the file's copy of its source gives ---------- */

static Val value_at(Job *j, const Shown *t, Sums *s, const Line *r, const Line *c)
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

static int prove(Job *j, Shown *t)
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
static void learn(Job *j, Shown *t)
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

static void items_now(Job *j, Shown *t, int i)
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

static int ready(Job *j, Shown *t)   /* (what of it would come out otherwise in Excel, now that it's known what's in the source) */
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

static int every_shown(Job *j, const Shown *t, const Sums *s)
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

static int cells_of(Job *j, Shown *t)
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

static int meet(Rect a, Rect b) { return a.r0 <= b.r1 && b.r0 <= a.r1 && a.c0 <= b.c1 && b.c0 <= a.c1; }
static int within(Rect a, int r, int c) { return r >= a.r0 && r <= a.r1 && c >= a.c0 && c <= a.c1; }

/* what's where it'd go */
static int fits(Job *j, Shown *t)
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

static void table_out(Job *j, Shown *t, int nf)   /* (nf: how many fields it had) */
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

static void cache_out(Job *j)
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
	Mem m = {(const char *)r->data, r->n};
	Xml x;
	int e, depth = 0, done = 0;
	const CacheField **in = take(h, (size_t)(j->src.c1 - j->src.c0 + 1) * sizeof *in);
	for (int i = 0; i < j->nf; i++)
		if (j->f[i].col >= 0)
			in[j->f[i].col] = &j->f[i];
	add(o, xml_head);
	xml_open(&x, mem_read, &m);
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
