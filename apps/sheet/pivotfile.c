/* Pivot tables of an .xlsx: their parts of the file are kept and written back as they were, for as long as the cells they
 * fill still have what they put there. (What moves with rows put in or taken out is told where it is.) Refreshed, their parts
 * are others: pivot.c */
#include "files.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *room(void *p, size_t n)
{
	void *q = realloc(p, n ? n : 1);
	if (!q)
		abort();
	return q;
}

/* ---------- reading ---------- */

typedef struct { char id[64], to[256]; int kind; } Rel;   /* (kind: REL_...) */
enum { REL_OTHER, REL_PIVOT, REL_CACHE, REL_RECORDS, REL_OUTSIDE };

static void rels_name(const char *part, char *out, size_t n)
{
	const char *base = strrchr(part, '/');
	snprintf(out, n, "%.*s_rels/%s.rels", base ? (int)(base - part) + 1 : 0, part, base ? base + 1 : part);
}

static int rels_of(const Zip *z, const char *part, Rel **out)   /* (where a part's relations go, from the top of the file) */
{
	char name[400];
	ZipIn f;
	Xml x;
	int k, n = 0;
	*out = NULL;
	rels_name(part, name, sizeof name);
	if (zip_entry(z, name, &f) != 0)
		return 0;
	xml_open(&x, zip_read, &f);
	while ((k = xml_next(&x)) > 0) {
		const char *id = k == XML_START && !strcmp(xml_local(x.name), "Relationship") ? xml_attr(&x, "Id") : NULL, *to = id ? xml_attr(&x, "Target") : NULL, *type = id ? xml_attr(&x, "Type") : NULL, *mode = id ? xml_attr(&x, "TargetMode") : NULL;
		if (!to || n >= 5000)
			continue;
		if (!(n & (n - 1)))
			*out = room(*out, (size_t)(n ? n * 2 : 1) * sizeof **out);
		Rel *r = &(*out)[n++];
		const char *base = strrchr(part, '/'), *end = type ? strrchr(type, '/') : NULL;
		int l = base ? (int)(base - part) : 0;   /* (the folder it's in) */
		snprintf(r->id, sizeof r->id, "%s", id);
		end = end ? end + 1 : "";
		r->kind = mode && !strcmp(mode, "External") ? REL_OUTSIDE : !strcmp(end, "pivotTable") ? REL_PIVOT : !strcmp(end, "pivotCacheDefinition") ? REL_CACHE : !strcmp(end, "pivotCacheRecords") ? REL_RECORDS : REL_OTHER;
		if (*to == '/')
			to++, l = 0;
		while (!strncmp(to, "../", 3)) {
			to += 3;
			while (l > 0 && part[--l] != '/')
				;
		}
		snprintf(r->to, sizeof r->to, "%.*s%s%s", l, part, l ? "/" : "", to);
	}
	xml_close(&x), zip_end(&f);
	return n;
}

static int kept(Book *b, const Zip *z, const char *name, const char *type)   /* (which of what's kept it is, + 1; 0: it isn't there) */
{
	for (int i = 0; i < b->nkeep; i++)
		if (!strcmp(b->keep[i].name, name))
			return i + 1;
	Text t = strncmp(name, "xl/pivot", 8) ? (Text){0} : part_whole(z, name);   /* (nowhere another part of ours could be) */
	if (!t.p)
		return 0;
	b->keep = room(b->keep, (size_t)(b->nkeep + 1) * sizeof *b->keep);
	b->keep[b->nkeep] = (Keep){.name = strdup(name), .type = strdup(type), .data = (uint8_t *)t.p, .n = t.n, .pivot = 1};
	return ++b->nkeep;
}

static int kept_rels(Book *b, const Zip *z, const char *part)
{
	char name[400];
	rels_name(part, name, sizeof name);
	return kept(b, z, name, "");
}

static void pivot_add(Tab *t, Pivot p)
{
	t->pivot = room(t->pivot, (size_t)(t->npivot + 1) * sizeof p);
	t->pivot[t->npivot++] = p;
}

static int ref_in(Book *b, const char *s, int slot, Rect *q)
{
	int at;
	return s && place_parse(b, s, GC(slot, 0), D_XLSX, &at, q) && at == slot;
}

static const char *elem(const char *p, const char *end, const char *name)   /* (where the next <name is; NULL: there's none) */
{
	size_t l = strlen(name);
	for (; p < end && (p = memchr(p, '<', (size_t)(end - p))); p++)
		if ((size_t)(end - p) > l + 1 && !memcmp(p + 1, name, l) && strchr(" />\t\r\n", p[l + 1]))
			return p;
	return NULL;
}

/* its cells, or those a cache reads (what: the element that says) */
static int place_in(Book *b, const Zip *z, int part, const char *what, int slot, Pivot *p)
{
	const Keep *k = &b->keep[part - 1];
	const char *s = (const char *)k->data;
	Xml x;
	ZipIn f;
	int e, ok = 0;
	if (!elem(s, s + k->n, what) || zip_entry(z, k->name, &f) != 0)   /* (not there by that very name: it couldn't be told where it's moved) */
		return 0;
	xml_open(&x, zip_read, &f);
	while (!ok && (e = xml_next(&x)) > 0) {
		if (e != XML_START || strcmp(xml_local(x.name), what))
			continue;
		const char *sheet = slot < 0 ? xml_attr(&x, "sheet") : NULL, *ref = xml_attr(&x, "ref");
		for (int s = 0; slot < 0 && sheet && s < b->nslot; s++)
			slot = b->tab[s] && !strcmp(b->tab[s]->name, sheet) ? s : slot;
		if (slot < 0 || !ref_in(b, ref, slot, &p->q))
			break;
		p->first = p->q, p->part = part, ok = slot + 1;
	}
	xml_close(&x), zip_end(&f);
	return ok;
}

/* what the kept parts say by number of the file's styles: those have to go on having the same ones */
static void numbers_of(const Book *b, const char *what, int least, int *most, unsigned char *some, int max)
{
	size_t l = strlen(what);
	for (int i = 0; i < b->nkeep; i++) {
		const char *p = b->keep[i].pivot ? (const char *)b->keep[i].data : NULL, *end = p ? p + b->keep[i].n : NULL;
		while (p && (p = memmem(p, (size_t)(end - p), what, l))) {
			int v = 0;
			for (p += l; p < end && *p >= '0' && *p <= '9' && v < 1000000; p++)
				v = v * 10 + *p - '0';
			if (v >= least && v < max)
				some[v] = 1, *most = v > *most ? v : *most;
		}
	}
}

static const char *elem_end(const char *p, const char *end, const char *name)   /* (past the end of the one at p) */
{
	char close[40];
	const char *g = memchr(p, '>', (size_t)(end - p));
	if (!g || g[-1] == '/')
		return g ? g + 1 : NULL;
	int l = snprintf(close, sizeof close, "</%s>", name);
	g = memmem(g, (size_t)(end - g), close, (size_t)l);
	return g ? g + l : NULL;
}

enum { MOST = 60000 };
static int styles_kept(Book *b, const Zip *z)   /* (0: they can't be) */
{
	unsigned char *some = calloc(MOST, 1);
	int fmts = -1, looks = -1, ok = 1;
	if (!some)
		abort();
	numbers_of(b, "umFmtId=\"", 164, &fmts, some, MOST);
	Text t = part_whole(z, "xl/styles.xml"), o = {0}, d = {0};
	const char *end = t.p + t.n, *p, *q;
	b->nold_fmt = 0;
	if (fmts >= 0 && t.p)
		for (p = t.p; (p = elem(p, end, "numFmt")) && (q = elem_end(p, end, "numFmt")); p = q) {
			const char *id = memmem(p, (size_t)(q - p), "numFmtId=\"", 10);
			int v = id ? atoi(id + 10) : -1;
			if (v >= 164 && v < MOST && some[v])
				text_add(&o, p, (size_t)(q - p)), some[v] = 0, b->nold_fmt++;
		}
	memset(some, 0, MOST);
	numbers_of(b, "xfId=\"", 0, &looks, some, MOST);
	b->nold_dxf = 0;
	if (looks >= 0) {
		const char *from = t.p ? elem(t.p, end, "dxfs") : NULL, *to = from ? elem_end(from, end, "dxfs") : NULL;
		for (p = from; to && p && b->nold_dxf <= looks && (p = elem(p, to, "dxf")) && (q = elem_end(p, to, "dxf")); p = q)
			text_add(&d, p, (size_t)(q - p)), b->nold_dxf++;
		ok = b->nold_dxf == looks + 1;
	}
	for (p = text_of(&d); ok && (p = strchr(p, '<')); p++) {   /* (a name of someone else's, that ours wouldn't explain) */
		const char *c = p + strcspn(p, ": />\t\r\n");
		ok = *c != ':';
	}
	free(some), free(t.p);
	b->old_fmt = o.p, b->old_dxf = d.p, b->fmt0 = fmts >= 0 ? fmts + 1 : 164;
	return ok;
}

static uint64_t hashed(uint64_t h, const void *p, size_t n)
{
	for (const uint8_t *s = p; n--; s++)
		h = (h ^ *s) * 0x100000001b3u;
	return h;
}

static uint64_t says(const Book *b, int slot, Rect q, int *some)   /* (what's in those cells, wherever they are) */
{
	uint64_t h = 0xcbf29ce484222325u;
	const Tab *t = b->tab[slot];
	*some = 0;
	for (int r = q.r0; r <= q.r1 && r <= t->maxrow; r++)
		for (int c = q.c0; c <= q.c1 && c <= t->maxcol; c++) {
			Cell k = book_get(b, GC(slot, c), r);
			if (!k.v.t && !k.f)
				continue;
			int at[4] = {r - q.r0, c - q.c0, k.v.t, k.f != 0};
			double d = k.v.d == 0 ? 0 : k.v.d;
			h = hashed(h, at, sizeof at), *some = 1;
			h = k.v.t == T_NUM ? hashed(h, &d, sizeof d) : k.v.t == T_STR ? hashed(h, b->str[k.v.s], b->slen[k.v.s]) : hashed(h, &k.v.s, sizeof k.v.s);
		}
	int size[2] = {q.r1 - q.r0, q.c1 - q.c0};
	return hashed(h, size, sizeof size);
}

/* those on a sheet; path: its part. (book: where the workbook's own relations go, and cache: its caches' numbers by them) */
static void pivots_of(Book *b, const Zip *z, const char *path, int slot, const Rel *book, int nbook, const Rel *cache, int ncache)
{
	Rel *rel, *more;
	int n = rels_of(z, path, &rel);
	for (int i = 0; i < n; i++) {
		if (rel[i].kind != REL_PIVOT)
			continue;
		Pivot p = {0};
		int part = 0, own = 0, def = 0, m = rels_of(z, rel[i].to, &more), ok = 0;
		for (int j = 0; j < m; j++)
			if (more[j].kind == REL_CACHE)
				for (int k = 0; k < nbook; k++)
					for (int c = 0; c < ncache; c++)
						if (!strcmp(book[k].to, more[j].to) && !strcmp(book[k].id, cache[c].id)) {
							part = kept(b, z, rel[i].to, "application/vnd.openxmlformats-officedocument.spreadsheetml.pivotTable+xml"), own = kept_rels(b, z, rel[i].to);
							def = kept(b, z, more[j].to, "application/vnd.openxmlformats-officedocument.spreadsheetml.pivotCacheDefinition+xml");
							if (def)
								b->keep[def - 1].cache = cache[c].kind;
						}
		ok = part && own && def && m == 1;
		free(more);
		if (ok && !b->keep[def - 1].seen) {   /* (its cache, the first time) */
			m = rels_of(z, b->keep[def - 1].name, &more);
			for (int j = 0; j < m && ok; j++) {
				int r = more[j].kind == REL_RECORDS ? kept(b, z, more[j].to, "application/vnd.openxmlformats-officedocument.spreadsheetml.pivotCacheRecords+xml") : 0;
				ok = r || more[j].kind == REL_OUTSIDE;
				if (r)
					b->keep[def - 1].need[1] = r;
			}
			int its = m && ok ? kept_rels(b, z, b->keep[def - 1].name) : 0;
			free(more), b->keep[def - 1].need[0] = its, b->keep[def - 1].seen = ok ? 1 : -1;
			Pivot from = {.source = 1};
			int s = ok ? place_in(b, z, def, "worksheetSource", -1, &from) : 0;
			if (s)
				pivot_add(b->tab[s - 1], from);
		}
		if (!ok || b->keep[def - 1].seen < 0 || !place_in(b, z, part, "location", slot, &p)) {
			b->lost |= LOST_PIVOT;
			continue;
		}
		b->keep[part - 1].need[0] = own, b->keep[part - 1].need[1] = def;
		pivot_add(b->tab[slot], p);
	}
	free(rel);
}

void pivots_in(Book *b, const Zip *z, char (*sheet)[256])
{
	Rel *book, *cache = NULL;
	int n = rels_of(z, "xl/workbook.xml", &book), m = 0, k, some = 0;
	ZipIn f;
	Xml x;
	for (int i = 0; i < n; i++)
		some |= book[i].kind == REL_CACHE;
	if (some && zip_entry(z, "xl/workbook.xml", &f) == 0) {
		xml_open(&x, zip_read, &f);
		while ((k = xml_next(&x)) > 0) {
			if (k != XML_START || strcmp(xml_local(x.name), "pivotCache") || m >= 1000)
				continue;
			const char *id = NULL;
			for (int i = 0; i < x.nat; i++)
				id = !strcmp(xml_local(x.at[i].k), "id") ? x.at[i].v : id;
			if (!id)
				continue;
			cache = room(cache, (size_t)(m + 1) * sizeof *cache);
			cache[m] = (Rel){.kind = (int)between(attr_num(&x, "cacheId", 0), 0, 2e9)};
			snprintf(cache[m++].id, sizeof cache->id, "%s", id);
		}
		xml_close(&x), zip_end(&f);
	}
	for (int s = 0; s < b->nslot; s++)
		if (b->tab[s] && *sheet[s])
			pivots_of(b, z, sheet[s], s, book, n, cache, m);
	some = 0;
	for (int s = 0; s < b->nslot; s++)
		some += b->tab[s] ? b->tab[s]->npivot : 0;
	if (some && !styles_kept(b, z)) {
		b->lost |= LOST_PIVOT;
		for (int s = 0; s < b->nslot; s++)
			if (b->tab[s])
				b->tab[s]->npivot = 0;
	}
	for (int s = 0; s < b->nslot; s++)
		for (int i = 0; b->tab[s] && i < b->tab[s]->npivot; i++)
			b->tab[s]->pivot[i].says = pivot_says(b, s, b->tab[s]->pivot[i].q);
	free(book), free(cache);
}

/* ---------- as they are now ---------- */

uint64_t pivot_says(const Book *b, int slot, Rect q)
{
	int some;
	return says(b, slot, q, &some);
}

int pivot_still(const Book *b, int slot, const Pivot *p)   /* (1: what it put there is still there; 0: it isn't; -1: there's nothing there any more) */
{
	int some = 0;
	if (p->q.r1 < p->q.r0 || p->q.c1 < p->q.c0)
		return -1;
	uint64_t h = says(b, slot, p->q, &some);
	return h == p->says ? 1 : some ? 0 : -1;
}

int pivots_lost(const Book *b, int all)
{
	for (int i = 0; i < b->ntab; i++) {
		const Tab *t = b->tab[b->order[i]];
		for (int k = 0; k < t->npivot; k++)
			if (!t->pivot[k].source) {
				int s = pivot_still(b, b->order[i], &t->pivot[k]);
				if (!s || (all && s > 0))
					return 1;
			}
	}
	return 0;
}

static void wanted(Book *b, int part)
{
	Keep *k = part ? &b->keep[part - 1] : NULL;
	if (!k || k->on)
		return;
	k->on = 1;
	for (int i = 0; i < 2; i++)
		wanted(b, k->need[i]);
}

int pivots_ready(Book *b)
{
	int n = 0;
	for (int i = 0; i < b->nkeep; i++)
		b->keep[i].on = !b->keep[i].pivot;
	for (int i = 0; i < b->ntab; i++) {
		Tab *t = b->tab[b->order[i]];
		for (int k = 0; k < t->npivot; k++) {
			t->pivot[k].on = !t->pivot[k].source && pivot_still(b, b->order[i], &t->pivot[k]) == 1;
			if (t->pivot[k].on)
				wanted(b, t->pivot[k].part), n++;
		}
	}
	return n;
}

/* ---------- writing ---------- */

static const char *attr_at(const char *p, const char *end, const char *name, size_t *n)   /* (what an attribute says, in the tag at p) */
{
	const char *g = memchr(p, '>', (size_t)(end - p));
	size_t l = strlen(name);
	for (; g && p + l + 2 < g; p++)
		if (strchr(" \t\r\n", *p) && !memcmp(p + 1, name, l) && p[l + 1] == '=' && strchr("\"'", p[l + 2])) {
			const char *q = memchr(p + l + 3, p[l + 2], (size_t)(g - p) - l - 3);
			*n = q ? (size_t)(q - p) - l - 3 : 0;
			return q ? p + l + 3 : NULL;
		}
	return NULL;
}

static void part_out(const Book *b, ZipOut *z, const Keep *k, int part)   /* (as it was, but for where its cells are when they've moved) */
{
	const char *p = (const char *)k->data, *end = p + k->n;
	for (int i = 0; i < b->ntab; i++) {
		const Tab *t = b->tab[b->order[i]];
		for (int j = 0; j < t->npivot; j++) {
			const Pivot *v = &t->pivot[j];
			if (v->part != part || v->q.r1 < v->q.r0 || v->q.c1 < v->q.c0)
				continue;
			const char *e = elem(p, end, v->source ? "worksheetSource" : "location"), *a;
			char from[24], to[24];
			size_t n;
			cell_name(from, sizeof from, v->q.r0, v->q.c0), cell_name(to, sizeof to, v->q.r1, v->q.c1);
			for (int step = 0; e && step < 2; step++) {   /* (whichever of the two is first, and the other) */
				size_t rn = 0, sn = 0;
				const char *r = attr_at(e, end, "ref", &rn), *s = v->source ? attr_at(e, end, "sheet", &sn) : NULL;
				r = r && r >= p ? r : NULL, s = s && s >= p ? s : NULL;
				a = !r ? s : !s ? r : r < s ? r : s, n = a == r ? rn : sn;
				if (!a)
					break;
				if (a == r && memcmp(&v->q, &v->first, sizeof v->q)) {
					zip_write(z, p, (size_t)(a - p)), zip_put(z, from);
					if (strcmp(from, to))
						zip_put(z, ":"), zip_put(z, to);
					p = a + n;
				} else if (a == s && v->renamed)
					zip_write(z, p, (size_t)(a - p)), zip_text(z, t->name, strlen(t->name)), p = a + n;
				else
					zip_write(z, p, (size_t)(a + n - p)), p = a + n;
			}
		}
	}
	zip_write(z, p, (size_t)(end - p));
}

#define REL "http://schemas.openxmlformats.org/officeDocument/2006/relationships"

void parts_out(const Book *b, ZipOut *z)
{
	for (int i = 0; i < b->nkeep; i++) {
		const Keep *k = &b->keep[i];
		if (k->on)
			zip_begin(z, k->name, 1), k->pivot && *k->type ? part_out(b, z, k, i + 1) : zip_write(z, k->data, k->n);
	}
}

static int is_cache(const Keep *k) { return k->on && k->pivot && k->seen > 0; }

void pivots_book_rels(const Book *b, ZipOut *z)
{
	for (int i = 0; i < b->nkeep; i++)
		if (is_cache(&b->keep[i]))
			zip_printf(z, "<Relationship Id=\"pivot%d\" Type=\"" REL "/pivotCacheDefinition\" Target=\"", i), zip_text(z, b->keep[i].name + 3, strlen(b->keep[i].name) - 3), zip_put(z, "\"/>");
}

void pivots_book(const Book *b, ZipOut *z)
{
	int some = 0;
	for (int i = 0; i < b->nkeep; i++)
		if (is_cache(&b->keep[i]))
			zip_printf(z, "%s<pivotCache cacheId=\"%d\" r:id=\"pivot%d\"/>", some++ ? "" : "<pivotCaches>", b->keep[i].cache, i);
	zip_put(z, some ? "</pivotCaches>" : "");
}

void pivots_rels(const Book *b, const Tab *t, ZipOut *z)
{
	for (int i = 0; i < t->npivot; i++)
		if (t->pivot[i].on) {
			const char *n = b->keep[t->pivot[i].part - 1].name + 3;   /* (from beside the sheets' folder) */
			zip_printf(z, "<Relationship Id=\"pivot%d\" Type=\"" REL "/pivotTable\" Target=\"../", i + 1), zip_text(z, n, strlen(n)), zip_put(z, "\"/>");
		}
}
