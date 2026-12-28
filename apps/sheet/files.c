/* What the kinds of file have in common, and .csv (see files.h). */
#include "../../common/i18n.h"
#include "../works/put.h"
#include "files.h"
#include "util.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

void text_add(Text *t, const char *s, size_t n)
{
	if (t->n + n + 1 > t->cap && !(t->p = realloc(t->p, t->cap = (t->n + n + 1) * 2)))
		abort();
	memcpy(t->p + t->n, s, n);
	t->p[t->n += n] = 0;
}

void text_printf(Text *t, const char *fmt, ...)
{
	char b[1024];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	text_add(t, b, n < 0 ? 0 : n < (int)sizeof b ? (size_t)n : sizeof b - 1);
}

Text part_whole(const Zip *z, const char *name)
{
	Text t = {0};
	ZipIn f;
	char q[16384];
	size_t k;
	if (zip_entry(z, name, &f) != 0)
		return t;
	while ((k = zip_read(&f, q, sizeof q)) > 0 && t.n < 256u << 20)
		text_add(&t, q, k);
	zip_end(&f);
	if (!t.n)
		free(t.p), t.p = NULL;
	return t;
}
/* ---------- an .xlsx's relations ---------- */

void rels_name(const char *part, char *out, size_t n)
{
	const char *base = strrchr(part, '/');
	snprintf(out, n, "%.*s_rels/%s.rels", base ? (int)(base - part) + 1 : 0, part, base ? base + 1 : part);
}

int rels_of(const Zip *z, const char *part, Rel **out)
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
		if (!to || n >= 1 << 16)
			continue;
		if (!(n & (n - 1)))
			*out = grown(*out, (size_t)(n ? n * 2 : 1) * sizeof **out);
		Rel *r = &(*out)[n++];
		const char *base = strrchr(part, '/'), *end = type ? strrchr(type, '/') : NULL;
		int l = base ? (int)(base - part) : 0;   /* (the folder it's in) */
		snprintf(r->id, sizeof r->id, "%s", id);
		end = end ? end + 1 : "";
		r->kind = mode && !strcmp(mode, "External") ? REL_OUTSIDE : !strcmp(end, "table") ? REL_TABLE : !strcmp(end, "theme") ? REL_THEME : !strcmp(end, "image") ? REL_IMAGE : !strcmp(end, "pivotTable") ? REL_PIVOT : !strcmp(end, "pivotCacheDefinition") ? REL_CACHE : !strcmp(end, "pivotCacheRecords") ? REL_RECORDS : REL_OTHER;
		if (*to == '/')
			to++, l = 0;
		while (!strncmp(to, "../", 3)) {
			to += 3;
			while (l > 0 && part[--l] != '/')
				;
		}
		if (r->kind == REL_OUTSIDE)
			*r->to = 0;
		else
			snprintf(r->to, sizeof r->to, "%.*s%s%s", l, part, l ? "/" : "", to);
	}
	xml_close(&x), zip_end(&f);
	return n;
}

const char *text_of(const Text *t) { return t->p ? t->p : ""; }

uint32_t error_in(const char *t)
{
	uint32_t e = 1;
	while (e < E_COUNT && strcmp(error_text(e, 0), t))
		e++;
	return e == E_COUNT ? E_VALUE : e;
}

double date_of(const char *a)
{
	int y, m, d, hh = 0, mm = 0, k = 0;
	double ss = 0;
	if (sscanf(a, "%d-%d-%d%n", &y, &m, &d, &k) < 3 || m < 1 || m > 12)
		return 0;
	if (a[k] == 'T' && sscanf(a + k + 1, "%d:%d:%lf", &hh, &mm, &ss) < 2)
		hh = mm = 0;
	return date_make(y, m, d) + (hh * 3600 + mm * 60 + ss) / 86400;
}

static unsigned x_number(const char *s, size_t n)   /* (_x000D_: which; 0: it isn't one) */
{
	unsigned v = 0;
	if (n < 7 || s[0] != '_' || s[1] != 'x' || s[6] != '_')
		return 0;
	for (int i = 2; i < 6; i++) {
		if (hexval((unsigned char)s[i]) < 0)
			return 0;
		v = v * 16 + (unsigned)hexval((unsigned char)s[i]);
	}
	return v;
}

size_t xtext_in(char *s, size_t n)
{
	size_t w = 0;
	for (size_t i = 0; i < n;) {
		unsigned v = x_number(s + i, n - i), l = 7;
		if (v >= 0xd800 && v < 0xe000) {   /* (half of one: with its other half, or it's left as it is) */
			unsigned lo = v < 0xdc00 ? x_number(s + i + 7, n - i - 7) : 0;
			v = lo >= 0xdc00 && lo < 0xe000 ? 0x10000 + ((v - 0xd800) << 10) + (lo - 0xdc00) : 0, l = 14;
		}
		if (v)
			w += (size_t)utf8_put(v, s + w), i += l;
		else
			s[w++] = s[i++];
	}
	return w;
}

void xtext_out(ZipOut *z, const char *s, size_t n, int attr)
{
	size_t from = 0;
	for (size_t i = 0; i < n; i++) {
		int c = (unsigned char)s[i];
		if (c == '_' ? !x_number(s + i, n - i) : c >= 32 || ((c == '\n' || c == '\t') && !attr))
			continue;
		zip_text(z, s + from, i - from), zip_printf(z, attr ? "_x%04x_" : "_x%04X_", c);
		from = i + 1;
	}
	zip_text(z, s + from, n - from);
}

char *xname_in(const char *s)
{
	char *o = xstrdup(s);
	o[xtext_in(o, strlen(o))] = 0;
	return o;
}

void text_xml(Text *t, const char *s, size_t n)
{
	for (size_t i = 0, from = 0; i <= n; i++) {
		const char *e = i == n ? "" : s[i] == '\n' ? "&#10;" : s[i] == '\t' ? "&#9;" : s[i] == '\r' ? "&#13;" : zip_letter(s[i]);
		if (e)
			text_add(t, s + from, i - from), text_add(t, e, strlen(e)), from = i + 1;
	}
}

char *num_text(double d, char *out, size_t n)
{
	for (int k = 15; k < 18; k++) {
		snprintf(out, n, "%.*g", k, d);
		if (strtod(out, NULL) == d)
			break;
	}
	return out;
}

double attr_num(const Xml *x, const char *k, double none)
{
	const char *a = xml_attr(x, k);
	char *e;
	double d = a ? strtod(a, &e) : none;
	return a && e == a ? none : d;
}

int attr_on(const Xml *x, const char *k, int none)
{
	const char *a = xml_attr(x, k);
	return a ? *a == '1' || *a == 't' : none;
}

int rows_used(const Tab *t, int block)
{
	for (int c = 0; c < t->ncol; c++)
		if (block < t->col[c].nb && t->col[c].b[block])
			return 1;
	return 0;
}

int cols_used(const Tab *t, int block, int *at)
{
	int n = 0;
	for (int c = 0; c < t->ncol; c++)
		if (block < t->col[c].nb && t->col[c].b[block])
			at[n++] = c;
	return n;
}

void formula_in(Book *b, Later *l, const char *t, int gc, int r, int dialect, int array)
{
	int64_t f = formula_compile(b, t, r, gc, dialect | (array ? D_ARRAY : 0));
	if (f >= 0 && !b->f[f].opaque) {
		book_put_formula(b, gc, r, (uint32_t)f);
		return;
	}
	if (l->n == l->cap && !(l->v = realloc(l->v, (size_t)(l->cap = l->cap ? l->cap * 2 : 64) * sizeof *l->v)))
		abort();
	l->v[l->n].t = strdup(t), l->v[l->n].gc = gc, l->v[l->n].r = r, l->v[l->n++].array = array;
}

void formula_later(Book *b, Later *l, int dialect)
{
	for (int i = 0; i < l->n; i++) {
		int64_t f = formula_compile(b, l->v[i].t, l->v[i].r, l->v[i].gc, dialect | (l->v[i].array ? D_ARRAY : 0));
		if (f < 0)
			f = formula_opaque(b, l->v[i].t, l->v[i].r, l->v[i].gc, dialect | (l->v[i].array ? D_ARRAY : 0));
		book_put_formula(b, l->v[i].gc, l->v[i].r, (uint32_t)f);
		free(l->v[i].t);
	}
	free(l->v);
	*l = (Later){0};
}

/* ---------- .csv ---------- */

/* a text file in UTF-8, whatever it was in (UTF-16 with its mark; else, if it isn't UTF-8, Windows' Latin letters) */
static char *read_text(const char *path, size_t *n, int *bom, int *more)   /* (more: it went on past what we'd take) */
{
	FILE *f = fopen(path, "rbe");
	Text t = {0};
	char b[65536];
	size_t k;
	*bom = 0;
	if (!f)
		return NULL;
	text_add(&t, "", 0);
	while ((k = fread(b, 1, sizeof b, f)) > 0 && t.n < 1u << 30)
		text_add(&t, b, k);
	int bad = ferror(f);
	*more = t.n >= 1u << 30;
	fclose(f);
	if (bad) {
		free(t.p);
		return NULL;
	}
	const unsigned char *p = (const unsigned char *)t.p;
	int le = t.n > 1 && p[0] == 0xff && p[1] == 0xfe, be = t.n > 1 && p[0] == 0xfe && p[1] == 0xff, latin = 0;
	if (t.n > 2 && !memcmp(p, "\xef\xbb\xbf", 3)) {
		*bom = 1;
		memmove(t.p, t.p + 3, t.n - 2), t.n -= 3;
		p = (const unsigned char *)t.p;
	}
	for (size_t i = 0; i < t.n && !le && !be && !latin;) {
		int l = p[i] < 0x80 ? 1 : p[i] >= 0xc2 && p[i] < 0xe0 ? 2 : p[i] >= 0xe0 && p[i] < 0xf0 ? 3 : p[i] >= 0xf0 && p[i] < 0xf5 ? 4 : 0;
		latin = !l || i + (size_t)l > t.n;
		for (int j = 1; j < l && !latin; j++)
			latin = (p[i + (size_t)j] & 0xc0) != 0x80;
		i += (size_t)(l ? l : 1);
	}
	if (le || be || latin) {
		Text o = {0};
		text_add(&o, "", 0);
		for (size_t i = latin ? 0 : 2; i < t.n;) {
			unsigned c = p[i];
			if (latin)
				i++, c = cp1252_in(c);
			else {
				if (i + 1 >= t.n)
					break;
				c = le ? p[i] | (unsigned)p[i + 1] << 8 : (unsigned)p[i] << 8 | p[i + 1], i += 2;
				if (c >= 0xd800 && c < 0xdc00 && i + 1 < t.n) {
					unsigned d = le ? p[i] | (unsigned)p[i + 1] << 8 : (unsigned)p[i] << 8 | p[i + 1];
					i += 2, c = 0x10000 + ((c - 0xd800) << 10) + (d - 0xdc00);
				}
			}
			char u[4];
			text_add(&o, u, (size_t)utf8_put(c & 0x1fffff, u));
		}
		free(t.p);
		t = o;
	}
	*n = t.n;
	return t.p;
}

/* what goes between its columns: the one there's as many of in each of the first lines */
static char separator(const char *p, const char *end)
{
	static const char seps[] = {';', '\t', ',', '|'};
	int best = 0;
	char is = 0;
	for (int k = 0; k < 4; k++) {
		int first = -1, same = 0, here = 0, quoted = 0, lines = 0;
		for (const char *q = p; q <= end && lines < 40; q++) {
			if (q < end && *q == '"')
				quoted = !quoted;
			if (q == end || (*q == '\n' && !quoted)) {
				if (q > p && !(q == end && q[-1] == '\n')) {
					if (first < 0)
						first = here;
					same += here == first && here > 0, lines++;
				}
				here = 0;
			} else if (*q == seps[k] && !quoted)
				here++;
		}
		if (k < 2 && first > 0 && same == lines)   /* (as many in every line: it's that, however many commas the numbers have) */
			return seps[k];
		int score = lines ? same * 100 / lines * 10 + (first > 9 ? 9 : first) : 0;
		if (first > 0 && score > best)
			best = score, is = seps[k];
	}
	return is ? is : loc_dec() == ',' ? ';' : ',';
}

int csv_load(Book *b, const char *path)
{
	size_t n;
	int bom, more;
	char *t = read_text(path, &n, &bom, &more);
	if (!t)
		return -1;
	const char *p = t, *end = t + n;
	if (n > 5 && !strncmp(p, "<?xml", 5)) {   /* (a document of another kind, not a table) */
		free(t);
		return -1;
	}
	if (n > 5 && !strncasecmp(p, "sep=", 4) && p[5] && strchr("\r\n", p[5]))   /* (Excel's own word for it) */
		b->csv_sep = p[4], p = memchr(p, '\n', n) ? (char *)memchr(p, '\n', n) + 1 : end;
	else
		b->csv_sep = separator(p, end);
	b->csv_bom = (uint8_t)bom;
	const char *base = strrchr(path, '/'), *dot;
	base = base ? base + 1 : path, dot = strrchr(base, '.');
	char name[128];
	int l = dot && dot > base ? (int)(dot - base) : (int)strlen(base);
	if (l > 31)
		for (l = 31; l && ((unsigned char)base[l] & 0xc0) == 0x80; l--)   /* (no letter cut in half) */
			;
	snprintf(name, sizeof name, "%.*s", l, base);
	for (char *q = name; *q; q++)
		if (strchr("[]*?:/\\", *q))
			*q = '_';
	if (!*name)
		snprintf(name, sizeof name, "%s1", _("Sheet"));
	int slot = book_add_tab(b, name, -1), r = 0, c = 0;
	if (b->csv_sep == ',')
		loc_use(".");   /* (a comma between the columns: a point in the numbers) */
	Text f = {0};
	b->loading++;
	while (p < end && r < ROWS) {
		int quoted = 0;
		f.n = 0;
		if (*p == '"') {
			quoted = 1;
			for (p++; p < end; p++) {
				if (*p == '"' && (++p >= end || *p != '"'))
					break;
				if (*p != '\r')
					text_add(&f, p, 1);
			}
		}
		const char *from = p;
		while (p < end && *p != b->csv_sep && *p != '\n' && *p != '\r')
			p++;
		text_add(&f, from, (size_t)(p - from));
		more |= f.n && c >= COLS;
		if (f.n && c < COLS) {
			Val v;
			char fm[80];
			size_t z = f.n > 1 && (*f.p == '-' || *f.p == '+');
			int digits = strspn(f.p + z, "0123456789") == f.n - z;   /* (007, and numbers too long to be ones: as they are) */
			if (!quoted && !(digits && ((f.p[z] == '0' && f.n - z > 1) || f.n - z > 15)) && parse_typed(b, f.p, &v, fm, sizeof fm)) {
				book_put_val(b, GC(slot, c), r, v);
				if (*fm)
					book_put_style(b, GC(slot, c), r, book_style(b, &(Style){.fmt = book_fmt(b, fm)}));
			} else
				book_put_val(b, GC(slot, c), r, val_str(b, f.p, f.n));
		}
		if (p < end && *p == b->csv_sep)
			p++, c++;
		else {
			p += p < end && *p == '\r', p += p < end && *p == '\n';
			r++, c = 0;
		}
	}
	if (more || p < end)
		b->lost |= LOST_ROWS;
	b->loading--;
	loc_use(NULL);
	free(f.p), free(t);
	return 0;
}

int csv_save(Book *b, const char *path, int slot)
{
	FILE *f = fopen(path, "wbe");
	const Tab *t = b->tab[slot];
	char o[1024], sep = b->csv_sep ? b->csv_sep : loc_sep();
	if (!f)
		return -1;
	int *has = grown(NULL, (size_t)(t->ncol + 1) * sizeof *has), nhas = 0;   /* (the columns with something in the rows about here) */
	if (b->csv_bom)
		fputs("\xef\xbb\xbf", f);
	if (sep == ',')
		loc_use(".");
	for (int r = 0; r <= t->maxrow; r++) {
		int last = -1;
		if (!(r & 255))
			nhas = cols_used(t, r >> 8, has);
		for (int i = nhas - 1; i >= 0 && last < 0; i--)
			if (book_val(b, GC(slot, has[i]), r).t)
				last = has[i];
		for (int c = 0; c <= last; c++) {
			Cell k = book_get(b, GC(slot, c), r);
			const char *s = o, *fm = b->fmt[b->style[k.st].fmt];
			size_t n;
			if (k.v.t == T_STR)
				s = b->str[k.v.s], n = b->slen[k.v.s];
			else if (k.v.t == T_NUM && !fmt_is_date(fm)) {   /* (all its figures: not only those shown) */
				num_text(k.v.d, o, sizeof o);
				for (char *q = o; *q; q++)
					*q = *q == '.' ? loc_dec() : *q;
				n = strlen(o);
			} else
				n = (size_t)fmt_value(b, k.v, fm, o, sizeof o, NULL);
			int quote = 0;
			for (size_t i = 0; i < n; i++)
				quote |= s[i] == sep || s[i] == '"' || s[i] == '\n' || s[i] == '\r';
			if (c)
				fputc(sep, f);
			if (quote)
				fputc('"', f);
			for (size_t i = 0; i < n; i++) {
				if (s[i] == '"')
					fputc('"', f);
				fputc(s[i], f);
			}
			if (quote)
				fputc('"', f);
		}
		fputs("\r\n", f);
	}
	loc_use(NULL), free(has);
	int bad = ferror(f) || fflush(f) != 0 || fsync(fileno(f)) != 0;
	return fclose(f) != 0 || bad ? -1 : 0;
}

/* ---------- any of them ---------- */

int file_kind(const char *path)
{
	Zip z;
	ZipIn in;
	int k = FILE_CSV;
	struct stat st;
	const char *e = strrchr(path, '.');
	if (e && stat(path, &st) == 0 && !st.st_size)   /* (nothing in it yet) */
		return !strcasecmp(e, ".ods") ? FILE_ODS : !strcasecmp(e, ".xlsx") || !strcasecmp(e, ".xlsm") ? FILE_XLSX : FILE_CSV;
	if (zip_open(&z, path) == 0) {
		if (zip_entry(&z, "[Content_Types].xml", &in) == 0)
			k = FILE_XLSX, zip_end(&in);
		else
			k = FILE_ODS;
		zip_close(&z);
	}
	return k;
}

Book *file_load(const char *path, int *kind)
{
	Book *b = book_new();
	struct stat st;
	*kind = file_kind(path);
	int empty = *kind != FILE_CSV && stat(path, &st) == 0 && !st.st_size;
	if (empty) {
		char n[64];
		snprintf(n, sizeof n, "%s1", _("Sheet")), book_add_tab(b, n, -1);
	}
	int bad = empty ? 0 : *kind == FILE_XLSX ? xlsx_load(b, path) : *kind == FILE_ODS ? ods_load(b, path) : csv_load(b, path);
	if (!bad && *kind == FILE_CSV) {   /* (not a table at all: a picture, a program) */
		const Tab *t = b->tab[0];
		for (int c = 0; c <= t->maxcol && c < 8 && !bad; c++)
			for (int r = 0; r <= t->maxrow && r < 50 && !bad; r++) {
				Val v = book_val(b, GC(0, c), r);
				bad = v.t == T_STR && memchr(b->str[v.s], 0, b->slen[v.s]) != NULL;
			}
	}
	if (bad || !b->ntab) {
		book_free(b);
		return NULL;
	}
	int seen = 0;
	for (int i = 0; i < b->ntab; i++)
		seen |= !b->tab[b->order[i]]->hidden;
	if (!seen)
		b->tab[b->order[0]]->hidden = 0;
	b->stale = b->fresh = 1;
	book_recalc(b);
	b->fresh = 0;
	return b;
}

typedef struct { Book *b; const char *path; int kind; } Saving;
static int saved(const char *tmp, void *arg)
{
	const Saving *s = arg;
	const char *e = strrchr(s->path, '.');
	return s->kind == FILE_XLSX ? xlsx_save(s->b, tmp, e && !strcasecmp(e, ".xlsm")) : s->kind == FILE_ODS ? ods_save(s->b, tmp) : csv_save(s->b, tmp, s->b->active);
}
int file_save(Book *b, const char *path, int kind) { return put_file(path, saved, &(Saving){b, path, kind}); }

int formula_kept(const Formula *f, int kind)
{
	if (!f->opaque || (f->opaque == 1 && f->n))
		return 1;
	if ((f->n ? f->opaque == OPAQUE_ODF : *f->text == 'o') != (kind == FILE_ODS))
		return 0;
	int text = 0;
	for (const char *p = f->text; kind == FILE_XLSX && *p; p++) {   /* (a table's column, another file's cells: what they're in isn't kept) */
		if (f->n && formula_mark(*p)) {
			p += 2;
			continue;
		}
		text ^= *p == '"';
		if (*p == '[' && !text)
			return 0;
	}
	return 1;
}

unsigned file_loses(const Book *b, int kind)
{
	unsigned k = b->lost;
	int looks = 0, unseen = 0, formulas = 0, tabs = 0;
	k |= pivots_lost(b, kind != FILE_XLSX) ? LOST_PIVOT : 0;
	for (int t = 0; t < b->nslot; t++) {
		int in = 0;
		for (int i = 0; i < b->ntab; i++)
			in |= b->order[i] == t;
		if (!in)
			continue;
		k |= b->tab[t]->ntable && kind != FILE_XLSX ? LOST_TABLE : 0;   /* (their names and looks: an .xlsx has them) */
		for (int i = 0; i < b->tab[t]->ncond; i++) {   /* (an .ods has nowhere for how many deviations from the average, nor for an icon that begins past a value) */
			const Cond *c = &b->tab[t]->cond[i];
			int more = c->kind == CF_AVERAGE && c->n;
			for (int m = 0; c->kind == CF_ICONS && m < c->nmark; m++)
				more |= c->mark[m].above;
			k |= kind == FILE_CSV || (kind == FILE_ODS && more) ? LOST_COND : 0;
		}
		tabs += b->tab[t]->maxrow >= 0 || kind != FILE_CSV;
		for (int c = 0; c < b->tab[t]->ncst; c++)   /* (its empty cells') */
			unseen |= style_grad(b, &b->style[b->tab[t]->cst[c]]) != NULL;
		for (int i = 0; kind == FILE_CSV && i < b->tab[t]->nchart; i++)
			k |= b->tab[t]->chart[i].pic ? LOST_PICTURE : LOST_CHART;
		for (int c = 0; c < b->tab[t]->ncol; c++)
			for (int i = 0; i < b->tab[t]->col[c].nb; i++) {
				const Block *q = b->tab[t]->col[c].b[i];
				for (int j = 0; q && j < BLOCK; j++) {
					if (q->f && q->f[j]) {
						const Formula *f = &b->f[q->f[j] - 1];
						formulas = 1;
						if (kind != FILE_CSV && !formula_kept(f, kind))
							k |= LOST_FORMULA;
					}
					if (q->st && q->st[j]) {
						Style s = b->style[q->st[j]];
						s.fmt = 0, unseen |= memcmp(&s.kept, &b->style[0].kept, sizeof s.kept) || style_grad(b, &s);
						looks |= memcmp(&s, &b->style[0], offsetof(Style, from)) != 0;
					}
				}
			}
	}
	if (kind == FILE_ODS && unseen)   /* (what an .xlsx has, and an .ods hasn't: of a fill that goes from one colour to another, only what it comes to on the whole) */
		k |= LOSE_LOOK;
	if (kind == FILE_CSV)
		k |= (tabs > 1 ? LOSE_SHEETS : 0) | (looks ? LOSE_LOOK : 0) | (formulas ? LOSE_FORMULAS : 0);
	return k;
}

/* ---------- filters ---------- */

void file_want(Book *b, char *out, size_t n, const char *op, const char *v)
{
	char *e, t[64];
	double d = strtod(v, &e);
	(void)b;
	if (*v && !*e) {
		fmt_general(d, t, sizeof t, loc_dec(), 15);
		v = t;
	}
	snprintf(out, n, "%s%s", op, v);
}

void file_wanted(const Book *b, char *out, size_t n, const char *v)
{
	Val x;
	char f[80];
	if (*v && parse_typed((Book *)b, v, &x, f, sizeof f) && x.t == T_NUM)
		num_text(x.d, out, n);
	else
		snprintf(out, n, "%s", v);
}
