/* Tables, as Excel has them: a part of a sheet with a name, its columns called by their headings, that formulas read by
 * those names. A formula has the places themselves too (so it's worked out as any other), and with them which table, which
 * of its rows and which columns they are, in one number: made places again when the table moves, and words when it's
 * written. */
#include "book.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

double part_code(const Part *p) { return ((p->id * 16384.0 + p->c0) * 16384 + p->c1) * 32 + p->rows; }
Part part_of(double d)
{
	uint64_t v = (uint64_t)d;
	return (Part){(uint32_t)(v >> 33), (int)(v >> 19 & 16383), (int)(v >> 5 & 16383), (int)(v & 31)};
}

Table *table_by_id(const Book *b, uint32_t id, int *slot)
{
	for (int s = 0; s < b->nslot; s++)
		for (int i = 0; b->tab[s] && i < b->tab[s]->ntable; i++)
			if (b->tab[s]->table[i].id == id) {
				*slot = s;
				return &b->tab[s]->table[i];
			}
	return NULL;
}

Table *table_named(const Book *b, const char *name, size_t n, int *slot)
{
	for (int s = 0; s < b->nslot; s++)
		for (int i = 0; b->tab[s] && i < b->tab[s]->ntable; i++) {
			Table *t = &b->tab[s]->table[i];
			if (strlen(t->name) == n && !strncasecmp(t->name, name, n)) {
				*slot = s;
				return t;
			}
		}
	return NULL;
}

Table *table_in(const Tab *t, int r, int c)
{
	for (int i = 0; i < t->ntable; i++) {
		const Rect *q = &t->table[i].q;
		if (r >= q->r0 && r <= q->r1 && c >= q->c0 && c <= q->c1)
			return &t->table[i];
	}
	return NULL;
}

Table *table_add(Book *b, int slot, const char *name, Rect q)
{
	Tab *t = b->tab[slot];
	t->table = realloc(t->table, (size_t)(t->ntable + 1) * sizeof *t->table);
	if (!t->table)
		abort();
	Table *n = &t->table[t->ntable++];
	*n = (Table){.id = ++b->tables, .name = strdup(name), .q = q, .head = 1, .rows = 1};
	if (!(n->col = calloc((size_t)(q.c1 - q.c0 + 1), sizeof *n->col)))
		abort();
	return n;
}

void table_free(Table *t)
{
	for (int i = 0; t->col && i <= t->q.c1 - t->q.c0; i++)
		free(t->col[i].name);
	free(t->col), free(t->name);
	*t = (Table){0};
}

void tables_copy(Tab *n, const Tab *t)
{
	n->ntable = t->ntable, n->table = t->ntable ? malloc((size_t)t->ntable * sizeof *t->table) : NULL;
	if (t->ntable && !n->table)
		abort();
	for (int i = 0; i < t->ntable; i++) {
		const Table *o = &t->table[i];
		Table *p = &n->table[i];
		int w = o->q.c1 - o->q.c0 + 1;
		*p = *o, p->name = strdup(o->name);
		if (!(p->col = malloc((size_t)w * sizeof *p->col)))
			abort();
		for (int k = 0; k < w; k++)
			p->col[k].name = o->col[k].name ? strdup(o->col[k].name) : NULL, p->col[k].calc = o->col[k].calc;
	}
}

void table_col(const Book *b, int slot, const Table *t, int i, char *out, size_t n)
{
	Cell k = t->head ? book_get(b, GC(slot, t->q.c0 + i), t->q.r0) : (Cell){0};
	*out = 0;
	if (k.v.t)   /* (what its heading says now) */
		fmt_value(b, k.v, k.v.t == T_STR ? "" : b->fmt[b->style[k.st].fmt], out, n, NULL);
	if (!*out && t->col[i].name)
		snprintf(out, n, "%s", t->col[i].name);
	if (!*out)
		snprintf(out, n, "Column%d", i + 1);
	char *w = out;
	for (const char *p = out; *p; p++)   /* (a line in it ends with one letter, whatever the cell has) */
		if (*p != '\r')
			*w++ = *p;
	*w = 0;
}

int table_col_named(const Book *b, int slot, const Table *t, const char *name)
{
	char h[1024];
	for (int i = 0; i <= t->q.c1 - t->q.c0; i++) {
		table_col(b, slot, t, i, h, sizeof h);
		if (!strcasecmp(h, name) || (t->col[i].name && !strcasecmp(t->col[i].name, name)))
			return i;
	}
	return -1;
}

int part_place(const Table *t, const Part *p, Rect *q)
{
	int w = t->q.c1 - t->q.c0, cols = p->rows & PART_COLS, first = t->q.r0 + t->head, last = t->q.r1 - t->total;
	*q = (Rect){first, t->q.c0 + (cols ? p->c0 : 0), last, t->q.c0 + (cols ? p->c1 : w)};
	int rows = p->rows & ~PART_COLS;
	if (rows == PART_ROW)
		return p->c1 <= w;
	if (rows & PART_HEAD)
		q->r0 = t->q.r0, q->r1 = rows & PART_DATA ? q->r1 : t->q.r0;
	if (rows & PART_TOTAL)
		q->r1 = t->q.r1, q->r0 = rows & (PART_DATA | PART_HEAD) ? q->r0 : t->q.r1;
	return p->c1 <= w && !(rows == PART_HEAD && !t->head) && !(rows == PART_TOTAL && !t->total) && q->r1 >= q->r0;
}

int table_moved(const Moves *m, const Table *t, Table *n)
{
	int *a = m->rows ? &n->q.r0 : &n->q.c0, *z = m->rows ? &n->q.r1 : &n->q.c1;
	n->q = t->q, n->head = t->head, n->total = t->total;
	if (m->rows) {
		n->head = t->head && moved(m, *a, AS_ONE) >= 0, n->total = t->total && moved(m, *z, AS_ONE) >= 0;
		if (moved(m, t->q.r1 - t->total, AS_LAST) < moved(m, t->q.r0 + t->head, AS_FIRST))   /* (no rows left between them) */
			return 0;
	}
	*a = moved(m, *a, AS_FIRST), *z = moved(m, *z, AS_LAST);
	return *z >= *a && moved(m, m->rows ? t->q.r1 : t->q.c1, AS_ONE) < (m->rows ? ROWS : COLS);
}

int part_moved(const Moves *m, const Table *t, const Table *n, Part *p)
{
	if (m->rows || !(p->rows & PART_COLS))
		return 1;
	int a = moved(m, t->q.c0 + p->c0, AS_FIRST), z = moved(m, t->q.c0 + p->c1, AS_LAST);
	p->c0 = a - n->q.c0, p->c1 = z - n->q.c0;
	return z >= a;
}

void tables_shift(Tab *t, const Moves *m)
{
	int k = 0;
	for (int i = 0; i < t->ntable; i++) {
		Table *o = &t->table[i], n = *o;
		if (!table_moved(m, o, &n)) {
			table_free(o);
			continue;
		}
		if (!m->rows) {   /* (its columns: each in its new place, those put in with none of their own) */
			int w = n.q.c1 - n.q.c0 + 1;
			if (!(n.col = calloc((size_t)w, sizeof *n.col)))
				abort();
			for (int c = o->q.c0; c <= o->q.c1; c++) {
				int to = moved(m, c, AS_ONE) - n.q.c0;
				if (moved(m, c, AS_ONE) >= 0 && to >= 0 && to < w)
					n.col[to] = o->col[c - o->q.c0];
				else
					free(o->col[c - o->q.c0].name);
			}
			free(o->col);
		}
		t->table[k++] = n;
	}
	t->ntable = k;
}

/* the words for its parts: the file's, and Brazil's and Portugal's */
static const char *const words[][2] = {{"All", "Tudo"}, {"Headers", "Cabeçalhos"}, {"Data", "Dados"}, {"Totals", "Totais"}, {"This Row", "Esta Linha"}};
static const int bits[] = {PART_ALL, PART_HEAD, PART_DATA, PART_TOTAL, PART_ROW};

static int name_in(const char **at, char end, char *out, size_t n)   /* (up to its end, what's marked with a ' as it is) */
{
	const char *p = *at;
	size_t k = 0;
	for (; *p && *p != end; p++) {
		if (*p == '\'' && p[1])
			p++;
		else if (*p == '[')
			return 0;
		if (k + 1 >= n)
			return 0;
		if (*p != '\r')
			out[k++] = *p;
	}
	out[k] = 0;
	*at = p + 1;
	return *p == end;
}

static int word_in(const char **at, int *rows)   /* (#Headers]: 1 when it's one of them) */
{
	for (size_t i = 0; i < sizeof words / sizeof *words; i++)
		for (int j = 0; j < 2; j++) {
			size_t l = strlen(words[i][j]);
			if (!strncasecmp(*at + 1, words[i][j], l) && (*at)[1 + l] == ']') {
				*rows |= bits[i], *at += l + 2;
				return 1;
			}
		}
	return 0;
}

int part_parse(const Book *b, int slot, const Table *t, const char **at, Part *p)
{
	const char *s = *at;
	char h[1024];
	*p = (Part){.id = t->id};
	if (*s != '[')   /* (its name alone: what's in it) */
		return p->rows = PART_DATA;
	s++;
	while (*s == ' ')
		s++;
	int one = 0, some = *s == '[';
	if (*s == '@')
		p->rows = PART_ROW, s++, some = *s == '[';
	if (*s == ']')
		s++, one = 1;
	else if (*s == '#')
		one = word_in(&s, &p->rows);
	else if (!some) {
		if (!name_in(&s, ']', h, sizeof h) || (p->c0 = p->c1 = table_col_named(b, slot, t, h)) < 0)
			return 0;
		p->rows |= PART_COLS, one = 1;
	}
	while (some && !one) {   /* ([#Headers],[#Data],[One]:[Another]) */
		while (*s == ' ' || *s == ',' || *s == ';')
			s++;
		if (*s == ']') {
			s++, one = 1;
			break;
		}
		if (*s++ != '[')
			return 0;
		if (*s == '#') {
			if (!word_in(&s, &p->rows))
				return 0;
			continue;
		}
		if (p->rows & PART_COLS || !name_in(&s, ']', h, sizeof h) || (p->c0 = p->c1 = table_col_named(b, slot, t, h)) < 0)
			return 0;
		p->rows |= PART_COLS;
		if (*s == ':' && s[1] == '[') {
			s += 2;
			if (!name_in(&s, ']', h, sizeof h) || (p->c1 = table_col_named(b, slot, t, h)) < 0)
				return 0;
			if (p->c1 < p->c0) {
				int c = p->c0;
				p->c0 = p->c1, p->c1 = c;
			}
		}
	}
	if (!one)
		return 0;
	int rows = p->rows & ~PART_COLS;
	p->rows |= rows ? 0 : PART_DATA;
	*at = s;
	return !(rows & PART_ROW) || rows == PART_ROW;
}

static size_t put(char *out, size_t n, size_t k, const char *s)
{
	size_t l = strlen(s);
	if (l < n && k < n - l)
		memcpy(out + k, s, l + 1);
	return k + l;
}

static size_t put_col(char *out, size_t n, size_t k, const Book *b, int slot, const Table *t, int i, int *odd)
{
	char h[1024], e[2 * sizeof h];
	size_t j = 0;
	table_col(b, slot, t, i, h, sizeof h);
	for (const char *p = h; *p; p++) {
		if (strchr("[]#'@", *p))
			e[j++] = '\'';
		*odd |= strchr("\t\n,:.[]#'\"{}$^&*+=-<>/@() ", *p) != NULL;
		e[j++] = *p;
	}
	e[j] = 0;
	return put(out, n, k, e);
}

void part_text(const Book *b, int slot, const Table *t, const Part *p, int own, int local, char *out, size_t n)
{
	int rows = p->rows & ~PART_COLS, cols = p->rows & PART_COLS, pt = local && loc_pt(), odd = 0, many = 0;
	size_t k = 0;
	char sep[2] = {local ? loc_sep() : ',', 0};
	*out = 0;
	if (!(local && own && rows == PART_ROW))
		k = put(out, n, k, t->name);
	if (rows == PART_DATA && !cols) {
		put(out, n, k, local ? "" : "[]");
		return;
	}
	if (rows == PART_ROW && local) {
		k = put(out, n, k, "[@");
		if (cols) {
			size_t at = k;
			k = put_col(out, n, k, b, slot, t, p->c0, &odd);
			if (odd || p->c1 != p->c0) {
				k = put(out, n, at, "["), k = put_col(out, n, k, b, slot, t, p->c0, &odd), k = put(out, n, k, "]");
				if (p->c1 != p->c0)
					k = put(out, n, k, ":["), k = put_col(out, n, k, b, slot, t, p->c1, &odd), k = put(out, n, k, "]");
			}
		}
		put(out, n, k, "]");
		return;
	}
	for (int i = 0; i < 5; i++)
		many += rows != PART_ALL ? i && rows & bits[i] && rows != PART_DATA : !i;
	int inner = many + cols / PART_COLS > 1 || (cols && p->c1 != p->c0), some = 0;
	k = put(out, n, k, inner ? "[[" : "[");
	for (int i = 0; i < 5 && many; i++) {
		if (rows == PART_ALL ? i : !i || !(rows & bits[i]))
			continue;
		if (some++)
			k = put(out, n, k, "]"), k = put(out, n, k, sep), k = put(out, n, k, "[");
		k = put(out, n, k, "#"), k = put(out, n, k, words[i][pt != 0]);
	}
	if (cols) {
		if (some)
			k = put(out, n, k, "]"), k = put(out, n, k, sep), k = put(out, n, k, "[");
		k = put_col(out, n, k, b, slot, t, p->c0, &odd);
		if (p->c1 != p->c0)
			k = put(out, n, k, "]:["), k = put_col(out, n, k, b, slot, t, p->c1, &odd);
	}
	put(out, n, k, inner ? "]]" : "]");
}

/* a name no other has, for a copy of one (also: a sheet that isn't among the book's yet) */
char *table_name_new(const Book *b, const Tab *also, const char *like)
{
	size_t l = strlen(like);
	int slot;
	char *n = malloc(l + 16);
	if (!n)
		abort();
	while (l > 1 && like[l - 1] >= '0' && like[l - 1] <= '9')
		l--;
	for (int i = 1; ; i++) {
		snprintf(n, l + 16, "%.*s%d", (int)l, like, i);
		int taken = table_named(b, n, strlen(n), &slot) != NULL;
		for (int k = 0; k < b->nname; k++)
			taken |= !strcasecmp(b->name[k].name, n);
		for (int k = 0; also && k < also->ntable; k++)
			taken |= !strcasecmp(also->table[k].name, n);
		if (!taken)
			return n;
	}
}

Table *table_filtered(const Tab *t)
{
	for (int i = 0; t->filtered && i < t->ntable; i++) {
		const Table *k = &t->table[i];
		const Rect *f = &t->filter;
		if (k->head && k->q.r0 == f->r0 && k->q.c0 == f->c0 && k->q.c1 == f->c1 && k->q.r1 - k->total == f->r1)
			return &t->table[i];
	}
	return NULL;
}
int filter_in_table(const Tab *t)
{
	const Rect *f = &t->filter;
	for (int i = 0; t->filtered && i < t->ntable; i++) {
		const Rect *q = &t->table[i].q;
		if (q->r0 <= f->r1 && q->r1 >= f->r0 && q->c0 <= f->c1 && q->c1 >= f->c0)
			return 1;
	}
	return 0;
}
