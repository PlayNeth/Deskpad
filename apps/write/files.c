/* What the kinds of file have in common (files.h): finding out which one it is, plain text, pictures' sizes, tables. */
#include "files.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

void buf_add(Buf *b, const void *s, size_t n)
{
	if (b->n + n + 1 > b->cap && !(b->p = realloc(b->p, b->cap = (b->n + n + 64) * 2)))
		abort();
	if (n)
		memcpy(b->p + b->n, s, n);
	b->n += n, b->p[b->n] = 0;
}

const char *xml_local(const char *n)
{
	const char *c = strchr(n, ':');
	return c ? c + 1 : n;
}

const char *xml_at(const Xml *x, const char *k)
{
	for (int i = 0; i < x->nat; i++)
		if (!strcmp(xml_local(x->at[i].k), k))
			return x->at[i].v;
	return NULL;
}

void *zip_whole(const Zip *z, const char *name, size_t *n)
{
	ZipIn f;
	Buf b = {0};
	char t[16384];
	size_t k;
	if (zip_entry(z, name, &f) != 0)
		return NULL;
	while ((k = zip_read(&f, t, sizeof t)) > 0 && b.n < (256u << 20))
		buf_add(&b, t, k);
	zip_end(&f);
	if (!b.p)
		buf_add(&b, "", 0);
	*n = b.n;
	return b.p;
}

static int be(const uint8_t *p) { return p[0] << 8 | p[1]; }
int pic_kind(const void *data, size_t n, const char **kind, int *w, int *h)
{
	const uint8_t *p = data;
	*w = *h = 0;
	if (n > 24 && !memcmp(p, "\x89PNG\r\n\x1a\n", 8)) {
		*kind = "png", *w = be(p + 18), *h = be(p + 22);
	} else if (n > 4 && p[0] == 0xff && p[1] == 0xd8) {
		*kind = "jpeg";
		for (size_t i = 2; i + 9 < n && p[i] == 0xff;) {
			int m = p[i + 1];
			if (m == 0xff) {
				i++;
				continue;
			}
			if (m >= 0xc0 && m <= 0xcf && m != 0xc4 && m != 0xc8 && m != 0xcc) {
				*h = be(p + i + 5), *w = be(p + i + 7);
				break;
			}
			i += 2 + (size_t)be(p + i + 2);
		}
	} else if (n > 10 && !memcmp(p, "GIF8", 4))
		*kind = "gif", *w = p[6] | p[7] << 8, *h = p[8] | p[9] << 8;
	else if (n > 26 && !memcmp(p, "BM", 2))
		*kind = "bmp", *w = p[18] | p[19] << 8, *h = p[22] | p[23] << 8;
	else
		return 0;
	return *w > 0 && *h > 0;
}

void look_font(Look *l, const char *name)
{
	memset(l->font, 0, sizeof l->font);
	snprintf(l->font, sizeof l->font, "%s", name);
}

/* ---------- styles ---------- */

void op_add(Ops *l, int op, int32_t v, int32_t w, const char *s)
{
	if (l->n == l->cap && !(l->o = realloc(l->o, (size_t)(l->cap = l->cap ? l->cap * 2 : 8) * sizeof *l->o)))
		abort();
	l->o[l->n] = (Op){.op = (uint8_t)op, .v = v, .w = w};
	if (s)
		snprintf(l->o[l->n].s, sizeof l->o->s, "%s", s);
	l->n++;
}

void ops_on(const Ops *o, Look *l, Set *s, int *hide)
{
	for (int i = 0; i < o->n; i++) {
		const Op *k = &o->o[i];
		if (l)
			switch (k->op) {
			case O_FONT: look_font(l, k->s); break;
			case O_SIZE: l->size = (uint16_t)(k->v < 2 ? 2 : k->v > 1000 ? 1000 : k->v); break;
			case O_FLAG: l->flags = (uint16_t)(k->w ? l->flags | k->v : l->flags & ~k->v); break;
			case O_COLOR: l->color = (uint32_t)k->v; break;
			case O_BACK: l->back = (uint32_t)k->v; break;
			case O_VERT: l->flags = (uint16_t)((l->flags & ~(L_SUP | L_SUB)) | k->v); break;
			case O_HIDE: if (hide) *hide = k->v; break;
			default: break;
			}
		if (!s || k->op < O_LETTERS)
			continue;
		switch (k->op) {
		case O_LEFT: s->left = k->v; break;
		case O_RIGHT: s->right = k->v; break;
		case O_FIRST: s->first = k->v; break;
		case O_BEFORE: s->before = k->v; break;
		case O_AFTER: s->after = k->v; break;
		case O_LINE: s->line = k->v > 31680 ? 31680 : k->v, s->spacing = (uint8_t)k->w; break;
		case O_ALIGN: s->align = (uint8_t)k->v; break;
		case O_RTL: s->rtl = k->v != 0; break;
		case O_KEEP: s->keep = k->v != 0; break;
		case O_WHOLE: s->whole = k->v != 0; break;
		case O_BREAKS: s->breaks = k->v != 0; break;
		case O_TIGHT: s->tight = k->v != 0; break;
		case O_LEVEL: s->level = (uint8_t)(k->v < 0 ? 0 : k->v > 8 ? 8 : k->v); break;
		case O_FILL: s->fill = (uint32_t)k->v; break;
		case O_UNDERLINE: s->rule = (uint32_t)k->v; break;
		case O_NUM: s->list = (uint16_t)k->v; break;
		case O_TAB: {
			int at = 0;
			while (at < s->ntab && s->tab[at].at < k->v)
				at++;
			if (at < s->ntab && s->tab[at].at == k->v)
				memmove(&s->tab[at], &s->tab[at + 1], (size_t)(--s->ntab - at) * sizeof *s->tab);
			if (!(k->w & 256) && s->ntab < MAX_TABS && k->v > 0) {
				memmove(&s->tab[at + 1], &s->tab[at], (size_t)(s->ntab++ - at) * sizeof *s->tab);
				s->tab[at] = (TabStop){k->v, (uint8_t)(k->w & 15), (k->w & 16) != 0};
			}
			break;
		}
		default: break;
		}
	}
}

/* ---------- tables ---------- */

TableIn *tablein_new(int from)
{
	TableIn *t = calloc(1, sizeof *t);
	if (!t)
		abort();
	t->from = from, t->r = -1, t->pad = 108;
	return t;
}

void tablein_cell(TableIn *t, CellLook c)
{
	if (t->ncell == t->ccell && !(t->cell = realloc(t->cell, (size_t)(t->ccell = t->ccell ? t->ccell * 2 : 64) * sizeof *t->cell)))
		abort();
	t->cell[t->ncell++] = (CellIn){c, t->r, t->c};
	t->rows = t->r + 1 > t->rows ? t->r + 1 : t->rows, t->cols = t->c + c.across > t->cols ? t->c + c.across : t->cols;
}

/* an empty paragraph for a cell, as those before it are set */
static Para blank(Doc *d, int table, int r, int c)
{
	Para p = {.look = doc_look(d, &d->style[ST_NORMAL].look), .set = doc_set(d, &d->style[ST_NORMAL].set), .table = table, .row = (int16_t)r, .col = (int16_t)c};
	return para_copy(&p);
}

void tablein_end(Doc *d, Text *b, TableIn *t, int room)
{
	int rows = t->rows, cols = t->cols > 63 ? 63 : t->cols;
	if (rows < 1 || cols < 1 || (long)rows * cols > 400000) {   /* (not one: its paragraphs, if any, as they are) */
		for (int i = t->from; i < b->n; i++)
			b->p[i].table = 0;
		free(t->cell), free(t);
		return;
	}
	Table *n = table_new(rows, cols, 0);
	int32_t sum = 0;
	for (int c = 0; c < cols; c++)
		n->width[c] = c < t->nwidth ? t->width[c] : 0;
	for (int i = 0, any = 0; i < cols; i++) {   /* (a column nobody gave a width: a share of the page) */
		any |= n->width[i] > 0;
		if (i == cols - 1 && !any)
			for (int c = 0; c < cols; c++)
				n->width[c] = room / cols;
	}
	for (int c = 0; c < cols; c++)
		n->width[c] = n->width[c] < 120 ? 720 : n->width[c], sum += n->width[c];
	if (sum > 40000)
		for (int c = 0; c < cols; c++)
			n->width[c] = (int32_t)((long long)n->width[c] * room / sum);
	for (int r = 0; r < rows && r < 2048; r++)
		n->height[r] = t->height[r] < 0 || t->height[r] > 30000 ? 0 : t->height[r];
	n->line = (int16_t)t->line, n->color = t->color, n->align = (uint8_t)t->align, n->head = t->head != 0, n->pad = t->pad < 0 || t->pad > 1000 ? 108 : t->pad;
	for (int i = 0; i < rows * cols; i++)
		n->cell[i].gone = 9;   /* (none came for it, so far) */
	for (int i = 0; i < t->ncell; i++) {
		CellIn *k = &t->cell[i];
		if (k->r >= rows || k->col >= cols || cell_of(n, k->r, k->col)->gone != 9)
			continue;
		CellLook c = k->c;
		c.across = (uint8_t)(k->col + c.across > cols ? cols - k->col : c.across ? c.across : 1);
		int up = k->r - 1;
		if (c.gone == 2) {   /* (goes on from the one above) */
			while (up >= 0 && cell_of(n, up, k->col)->gone == 2)
				up--;
			if (up < 0 || cell_of(n, up, k->col)->gone || cell_of(n, up, k->col)->across != c.across || k->r - up > 254)
				c.gone = 0;
			else
				cell_of(n, up, k->col)->down = (uint8_t)(k->r - up + 1);
		}
		c.down = 1;
		*cell_of(n, k->r, k->col) = c;
		for (int q = 1; q < c.across; q++)
			*cell_of(n, k->r, k->col + q) = (CellLook){1, 1, 1, 0, AUTO_COLOR};
	}
	for (int i = 0; i < rows * cols; i++)
		n->cell[i].gone = n->cell[i].gone == 9 ? 0 : n->cell[i].gone;
	int id = doc_table(d, n);
	/* its paragraphs in order, a cell without one given it, those of a cell that's covered dropped */
	Text out = {0};
	int k = t->from;
	for (int r = 0; r < rows; r++)
		for (int c = 0; c < cols; c++) {
			int had = 0;
			for (; k < b->n && (b->p[k].row < r || (b->p[k].row == r && b->p[k].col <= c)); k++) {
				Para *p = &b->p[k];
				if (p->row == r && p->col == c && !cell_of(n, r, c)->gone) {
					Para *o = text_push(&out);
					para_free(o);
					*o = *p, o->table = id, had = 1;
				} else
					para_free(p);
			}
			if (!had && !cell_of(n, r, c)->gone) {
				Para *o = text_push(&out);
				para_free(o);
				*o = blank(d, id, r, c);
			}
		}
	for (; k < b->n; k++)
		para_free(&b->p[k]);
	b->n = t->from;
	for (int i = 0; i < out.n; i++) {
		Para *p = text_push(b);
		para_free(p);
		*p = out.p[i];
	}
	free(out.p), table_free(n), free(t->cell), free(t);
}

void body_ends(Doc *d)
{
	for (int i = 0; i < TEXTS; i++) {
		Text *b = &d->text[i];
		if (!b->n || b->p[b->n - 1].table) {
			Para *p = text_push(b);
			para_free(p);
			*p = blank(d, 0, 0, 0);
		}
	}
}

/* ---------- plain text ---------- */

int txt_load(Doc *d, const char *t, size_t n)
{
	Text *b = &d->text[BODY];
	uint16_t lk = doc_look(d, &d->style[ST_NORMAL].look);
	Set s = d->style[ST_NORMAL].set;
	Buf u = {0};
	s.after = 0, s.line = 240;
	uint16_t st = doc_set(d, &s);
	text_clear(b);
	const uint8_t *q = (const uint8_t *)t;
	if (n >= 2 && ((q[0] == 0xff && q[1] == 0xfe) || (q[0] == 0xfe && q[1] == 0xff))) {   /* (UTF-16) */
		int big = q[0] == 0xfe;
		for (size_t i = 2; i + 1 < n; i += 2) {
			uint32_t c = big ? (uint32_t)(q[i] << 8 | q[i + 1]) : (uint32_t)(q[i + 1] << 8 | q[i]);
			char o[4];
			if (c >= 0xd800 && c < 0xdc00 && i + 3 < n)
				i += 2, c = 0x10000 + ((c - 0xd800) << 10) + ((big ? (uint32_t)(q[i] << 8 | q[i + 1]) : (uint32_t)(q[i + 1] << 8 | q[i])) - 0xdc00);
			buf_add(&u, o, (size_t)utf8_put(c & 0x1fffff, o));
		}
	} else {
		int ok = 1, len;
		if (n >= 3 && !memcmp(t, "\xef\xbb\xbf", 3))
			t += 3, n -= 3;
		for (size_t i = 0; i < n && ok; i += (size_t)len)
			ok = utf8_get(t + i, n - i > 8 ? 8 : (int)(n - i), &len) != 0xfffd || !memcmp(t + i, "\xef\xbf\xbd", n - i < 3 ? n - i : 3);
		if (ok)
			buf_add(&u, t, n);
		else
			for (size_t i = 0; i < n; i++) {   /* (Latin 1, then) */
				char o[4];
				buf_add(&u, o, (size_t)utf8_put((uint8_t)t[i], o));
			}
	}
	const char *a = buf_str(&u), *e = a + u.n;
	for (;;) {
		const char *z = memchr(a, '\n', (size_t)(e - a)), *w = z ? z : e;
		Para *p = text_push(b);
		p->look = lk, p->set = st;
		int len = (int)(w - a);
		if (len && a[len - 1] == '\r')
			len--;
		int from = 0;
		for (int i = 0; i <= len; i++)   /* (what isn't text left out) */
			if (i == len || ((uint8_t)a[i] < 32 && a[i] != '\t')) {
				para_add(p, a + from, i - from, lk);
				from = i + 1;
			}
		if (!z || (z + 1 == e && b->n > 0))
			break;
		a = z + 1;
	}
	free(u.p);
	return 0;
}

static int txt_save(const Doc *d, FILE *f)
{
	const Text *b = &d->text[BODY];
	for (int i = 0; i < b->n; i++) {
		const Para *p = &b->p[i];
		for (int k = 0; k < p->n; k++) {
			if (!strncmp(p->t + k, OBJECT, 3)) {
				k += 2;
				continue;
			}
			fputc(p->t[k], f);
		}
		int next = i + 1 < b->n && p->table && b->p[i + 1].table == p->table && b->p[i + 1].row == p->row && b->p[i + 1].col != p->col;
		fputc(next ? '\t' : '\n', f);
	}
	return 0;
}

/* ---------- any of them ---------- */

static char *slurp(const char *path, size_t *n)
{
	struct stat st;
	FILE *f = fopen(path, "re");
	if (!f)
		return NULL;
	if (fstat(fileno(f), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > (512 << 20)) {
		fclose(f);
		return NULL;
	}
	char *b = malloc((size_t)st.st_size + 1);
	*n = b ? fread(b, 1, (size_t)st.st_size, f) : 0;
	fclose(f);
	if (b)
		b[*n] = 0;
	return b;
}

Doc *file_load(const char *path, int *kind)
{
	Zip z;
	ZipIn in;
	Doc *d = doc_new();
	int bad = -1;
	if (zip_open(&z, path) == 0) {
		*kind = zip_entry(&z, "word/document.xml", &in) == 0 ? (zip_end(&in), FILE_DOCX) : FILE_ODT;
		zip_close(&z);
		bad = *kind == FILE_DOCX ? docx_load(d, path) : odt_load(d, path);
	} else {
		size_t n;
		char *t = slurp(path, &n);
		if (t) {
			*kind = n > 5 && !memcmp(t, "{\\rtf", 5) ? FILE_RTF : FILE_TXT;
			bad = *kind == FILE_RTF ? rtf_load(d, t, n) : txt_load(d, t, n);
			free(t);
		}
	}
	if (bad) {
		doc_free(d);
		return NULL;
	}
	body_ends(d);
	return d;
}

int file_save(Doc *d, const char *path, int kind)
{
	char tmp[4200];
	if (kind == FILE_DOCX)
		return docx_save(d, path);
	if (kind == FILE_ODT)
		return odt_save(d, path);
	struct stat st;
	snprintf(tmp, sizeof tmp, "%.4096s.new~", path);
	FILE *f = fopen(tmp, "we");
	if (!f)
		return -1;
	if (kind == FILE_RTF) {
		size_t n;
		char *t = rtf_make(d, 0, d->text[BODY].n, &n);
		fwrite(t, 1, n, f);
		free(t);
	} else
		txt_save(d, f);
	int bad = ferror(f);
	if (stat(path, &st) == 0)
		(void)fchmod(fileno(f), st.st_mode & 0777);
	bad |= fclose(f) != 0;
	if (bad || rename(tmp, path) != 0) {
		remove(tmp);
		return -1;
	}
	return 0;
}

unsigned file_loses(const Doc *d, int kind)
{
	unsigned l = d->lost;
	if (kind == FILE_TXT) {
		for (int i = 0; i < d->text[BODY].n; i++) {
			const Para *p = &d->text[BODY].p[i];
			const Look *u = &d->style[ST_NORMAL].look;
			for (int k = 0; k < p->nrun; k++) {
				const Look *o = &d->look[p->run[k].look];
				if (o->pic || o->flags != u->flags || o->color != u->color || o->size != u->size || strcmp(o->font, u->font))
					l |= LOST_LOOKS;
			}
			if (p->table || d->set[p->set].style || d->set[p->set].list || d->set[p->set].align)
				l |= LOST_LOOKS;
		}
		for (int i = HEADER; i <= FOOTER; i++)
			if (d->text[i].n > 1 || d->text[i].p[0].n)
				l |= LOST_LOOKS;
	}
	return l;
}
