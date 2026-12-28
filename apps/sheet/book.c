/* A workbook's cells, what reads what, working it out, and what was done to it (see book.h). */
#include "book.h"
#include "util.h"

#include <langinfo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static void *grow(void *p, size_t want, size_t have, size_t size)
{
	void *n = realloc(p, want * size);
	if (!n) {
		fprintf(stderr, "deskpad-sheet: out of memory\n");
		abort();
	}
	memset((char *)n + have * size, 0, (want - have) * size);
	return n;
}
#define ROOM(p, n, c) do { if ((n) == (c)) { size_t k_ = (c) ? (size_t)(c) * 2 : 64; p = grow(p, k_, (size_t)(c), sizeof *p); c = k_; } } while (0)

/* ---------- the pools: texts, looks, number formats ---------- */

static uint64_t hash(const void *p, size_t n)
{
	const uint8_t *b = p;
	uint64_t h = 1469598103934665603ull;
	while (n--)
		h = (h ^ *b++) * 1099511628211ull;
	return h ^ h >> 32;
}

uint32_t book_intern(Book *s, const char *t, size_t n)
{
	uint32_t i = (uint32_t)hash(t, n) & (s->nsslot - 1);
	for (; s->sslot[i]; i = (i + 1) & (s->nsslot - 1)) {
		uint32_t k = s->sslot[i] - 1;
		if (s->slen[k] == n && !memcmp(s->str[k], t, n))
			return k;
	}
	if (s->ns == s->cs) {
		uint32_t k = s->cs ? s->cs * 2 : 256;
		s->str = grow(s->str, k, s->cs, sizeof *s->str), s->slen = grow(s->slen, k, s->cs, 4), s->cs = k;
	}
	s->str[s->ns] = grow(NULL, n + 1, 0, 1);
	memcpy(s->str[s->ns], t, n);
	s->slen[s->ns] = (uint32_t)n;
	s->sslot[i] = ++s->ns;
	if (s->ns * 2 > s->nsslot) {
		s->nsslot *= 2;
		free(s->sslot);
		s->sslot = grow(NULL, s->nsslot, 0, 4);
		for (uint32_t k = 0; k < s->ns; k++) {
			for (i = (uint32_t)hash(s->str[k], s->slen[k]) & (s->nsslot - 1); s->sslot[i]; i = (i + 1) & (s->nsslot - 1))
				;
			s->sslot[i] = k + 1;
		}
	}
	return s->ns - 1;
}

uint16_t book_color(Book *b, Color c)
{
	for (int i = b->ncolor - 1; i >= 0; i--) {
		const Color *k = &b->color[i];
		if (k->rgb == c.rgb && k->kind == c.kind && k->n == c.n && k->tint == c.tint)
			return (uint16_t)(i + 1);
	}
	if (b->ncolor == 8000)
		return 0;
	ROOM(b->color, b->ncolor, b->ccolor);
	b->color[b->ncolor] = c;
	return (uint16_t)++b->ncolor;
}

static int grads_alike(const Grad *a, const Grad *b)
{
	if (a->n != b->n || a->path != b->path || a->turn != b->turn || memcmp(a->box, b->box, sizeof a->box))
		return 0;
	for (int i = 0; i < a->n; i++)
		if (a->stop[i].at != b->stop[i].at || a->stop[i].rgb != b->stop[i].rgb || a->stop[i].from != b->stop[i].from)
			return 0;
	return 1;
}

uint16_t book_grad(Book *b, Grad g)
{
	static uint32_t ids;
	int i = b->ngrad - 1;
	while (i >= 0 && !grads_alike(&b->grad[i], &g))
		i--;
	if (i >= 0)
		free(g.stop);
	else {
		ROOM(b->grad, b->ngrad, b->cgrad);
		g.id = ++ids, b->grad[i = b->ngrad++] = g;
	}
	uint16_t k = book_color(b, (Color){.rgb = grad_middle(&b->grad[i]), .kind = AS_GRADIENT, .n = i});
	if (!k)   /* (none has asked for it before, then: it's the last) */
		free(b->grad[--b->ngrad].stop);
	return k;
}

const Grad *style_grad(const Book *b, const Style *s)
{
	const Color *k = s->flags & S_FILL && s->from.color[C_FILL] ? &b->color[s->from.color[C_FILL] - 1] : NULL;
	return k && k->kind == AS_GRADIENT ? &b->grad[k->n] : NULL;
}

static void still_from(const Book *b, Style *s, int i, int there, uint32_t c)
{
	uint16_t k = s->from.color[i];
	if (k && (!there || k > b->ncolor || b->color[k - 1].rgb != c))
		s->from.color[i] = 0;
}

void style_tidy(const Book *b, Style *s)
{
	Style t;
	memset(&t, 0, sizeof t);   /* (nothing left over after the end of its letters' name) */
	snprintf(t.font, sizeof t.font, "%s", s->font);
	memcpy(s->font, t.font, sizeof s->font);
	s->color = s->flags & S_COLOR ? s->color & 0xffffff : 0, s->fill = s->flags & S_FILL ? s->fill & 0xffffff : 0;
	for (int i = 0; i < 4; i++)
		s->bcolor[i] = s->border[i] ? s->bcolor[i] & 0xffffff : 0, still_from(b, s, C_EDGE + i, s->border[i], s->bcolor[i]);
	s->kept.under = s->flags & S_UNDER ? s->kept.under : 0;
	if (!s->kept.slant || !s->kept.ways)
		s->kept.slant = s->kept.ways = 0, s->kept.scolor = 0;
	still_from(b, s, C_INK, 1, s->color), still_from(b, s, C_FILL, s->flags & S_FILL || s->kept.pattern, s->fill);
	still_from(b, s, C_SLANT, s->kept.slant, s->kept.scolor);
	s->from.color[C_BACK] = s->kept.pattern ? s->from.color[C_BACK] : 0;
}

uint16_t book_style(Book *b, const Style *want)
{
	static const Style plain;
	Style s = *want;
	style_tidy(b, &s);
	if (!memcmp(&s, &plain, sizeof s))   /* (the book's own, wherever its colours come from) */
		return 0;
	if (!memcmp(&s, &b->style[0], sizeof s))   /* (which isn't among the hashes: it can change) */
		return 0;
	uint32_t i = (uint32_t)hash(&s, sizeof s) & (b->nstslot - 1);
	for (; b->stslot[i]; i = (i + 1) & (b->nstslot - 1))
		if (!memcmp(&b->style[b->stslot[i]], &s, sizeof s))
			return b->stslot[i];
	if (b->nstyle == 65535)
		return 0;
	ROOM(b->style, b->nstyle, b->cstyle);
	b->style[b->nstyle] = s, b->stslot[i] = (uint16_t)b->nstyle++;
	if ((uint32_t)b->nstyle * 2 > b->nstslot) {
		b->nstslot *= 2, free(b->stslot), b->stslot = grow(NULL, b->nstslot, 0, sizeof *b->stslot);
		for (int k = 2; k < b->nstyle; k++) {
			for (i = (uint32_t)hash(&b->style[k], sizeof s) & (b->nstslot - 1); b->stslot[i]; i = (i + 1) & (b->nstslot - 1))
				;
			b->stslot[i] = (uint16_t)k;
		}
	}
	return (uint16_t)(b->nstyle - 1);
}

int looks_same(const Book *b, uint16_t s, uint16_t t) { return !memcmp(&b->style[s], &b->style[t], offsetof(Style, from)) && style_grad(b, &b->style[s]) == style_grad(b, &b->style[t]); }

uint16_t book_fmt(Book *b, const char *code)
{
	if (!strcasecmp(code, "General"))
		code = "";
	for (int i = 0; i < b->nfmt; i++)
		if (!strcmp(b->fmt[i], code))
			return (uint16_t)i;
	if (b->nfmt == 65535)
		return 0;
	ROOM(b->fmt, b->nfmt, b->cfmt);
	b->fmt[b->nfmt] = strdup(code);
	return (uint16_t)b->nfmt++;
}

Val val_str(Book *b, const char *t, size_t n) { return (Val){T_STR, book_intern(b, t, n), 0}; }

/* ---------- the sheets ---------- */

void page_usual(double *w, double *h)
{
	*w = 595.3, *h = 841.9;
#ifdef _NL_PAPER_WIDTH
	union { char *s; unsigned v; } a = {.s = nl_langinfo(_NL_PAPER_WIDTH)};   /* (a number where the others have text) */
	if (a.v == 216)
		*w = 612, *h = 792;
#endif
}

void page_text(Page *p, int i, const char *t, size_t n)
{
	free(p->text[i]);
	p->text[i] = n ? strndup(t, n) : NULL;
}

void page_head(Page *p, int foot, const char *t)
{
	int at = 1;   /* (the middle, until it says) */
	const char *from = t;
	for (int i = 0; i < 3; i++)
		page_text(p, foot * 3 + i, NULL, 0);
	for (;; t++) {
		int turn = *t == '&' && t[1] && strchr("LCRlcr", t[1]);
		if (*t && !turn) {
			t += *t == '&' && t[1];
			continue;
		}
		if (t > from)
			page_text(p, foot * 3 + at, from, (size_t)(t - from));
		if (!*t)
			break;
		at = strchr("Ll", t[1]) ? 0 : strchr("Cc", t[1]) ? 1 : 2, from = t + 2, t++;
	}
}

static Tab *tab_new(const char *name)
{
	Tab *t = grow(NULL, 1, 0, sizeof *t);
	t->name = strdup(name);
	t->maxrow = t->maxcol = -1;
	t->page = (Page){.left = 50.4, .right = 50.4, .top = 54, .bottom = 54, .head = 21.6, .foot = 21.6, .scale = 100, .r0 = -1, .r1 = -1, .c0 = -1, .c1 = -1, .area = {0, 0, -1, -1}};
	page_usual(&t->page.w, &t->page.h);
	return t;
}

static void filter_free(FilterCol *k)
{
	for (int i = 0; i < k->n; i++)
		free(k->v[i]);
	free(k->v), free(k->want[0]), free(k->want[1]);
}

void pic_let_go(Pic *p)
{
	if (!p || --p->uses > 0)
		return;
	free(p->data), free(p->px), free(p->cut), free(p);
}

void chart_free(Chart *c)
{
	for (int i = 0; i < c->n; i++)
		free(c->s[i].text);
	free(c->s), free(c->title), free(c->xname), free(c->yname), free(c->zname), free(c->alt), pic_let_go(c->pic);
	*c = (Chart){0};
}

static char *again_(const char *s) { return s ? strdup(s) : NULL; }

Chart chart_copy(const Chart *c)
{
	Chart n = *c;
	n.title = again_(c->title), n.xname = again_(c->xname), n.yname = again_(c->yname), n.zname = again_(c->zname), n.alt = again_(c->alt);
	if (n.pic)
		n.pic->uses++;
	n.s = c->n ? memcpy(grow(NULL, (size_t)c->n, 0, sizeof *n.s), c->s, (size_t)c->n * sizeof *n.s) : NULL;
	for (int i = 0; i < n.n; i++)
		n.s[i].text = again_(n.s[i].text);
	return n;
}

Chart *chart_add(Tab *t)
{
	t->chart = grow(t->chart, (size_t)t->nchart + 1, (size_t)t->nchart, sizeof *t->chart);
	Chart *c = &t->chart[t->nchart++];
	c->legend = CH_RIGHT, c->grid = 1, c->w = 480, c->h = 288;
	return c;
}

void chart_drop(Tab *t, int i)
{
	chart_free(&t->chart[i]);
	memmove(&t->chart[i], &t->chart[i + 1], (size_t)(--t->nchart - i) * sizeof *t->chart);
}

Series *series_add(Chart *c)
{
	c->s = grow(c->s, (size_t)c->n + 1, (size_t)c->n, sizeof *c->s);
	Series *s = &c->s[c->n++];
	s->name.slot = s->cats.slot = s->vals.slot = -1;
	return s;
}

static void tab_free(Tab *t)
{
	if (!t)
		return;
	for (int i = 0; i < t->nfc; i++)
		filter_free(&t->fc[i]);
	for (int i = 0; i < 6; i++)
		free(t->page.text[i]);
	for (int i = 0; i < t->nchart; i++)
		chart_free(&t->chart[i]);
	for (int i = 0; i < t->ntable; i++)
		table_free(&t->table[i]);
	conds_drop(t);
	free(t->table), free(t->pivot), free(t->chart), free(t->fc), free(t->hid);
	for (int c = 0; c < t->ncol; c++) {
		for (int i = 0; i < t->col[c].nb; i++)
			if (t->col[c].b[i])
				free(t->col[c].b[i]->s), free(t->col[c].b[i]->f), free(t->col[c].b[i]->st), free(t->col[c].b[i]);
		free(t->col[c].b), free(t->col[c].dep);
	}
	free(t->col), free(t->cw), free(t->rh), free(t->cst), free(t->merge), free(t->name), free(t);
}

static void *dup(const void *p, size_t n)
{
	if (!p || !n)
		return NULL;
	return memcpy(grow(NULL, n, 0, 1), p, n);
}

static void shown_copy(Tab *n, const Tab *t)   /* (which rows are shown, and the filter) */
{
	n->hid = dup(t->hid, (size_t)t->nhid * 2), n->nhid = t->nhid;
	n->filter = t->filter, n->filtered = t->filtered, n->nfc = t->nfc;
	n->fc = dup(t->fc, (size_t)t->nfc * sizeof *t->fc);
	for (int i = 0; i < n->nfc; i++) {
		FilterCol *k = &n->fc[i];
		k->v = dup(k->v, (size_t)k->n * sizeof *k->v);
		for (int j = 0; j < k->n; j++)
			k->v[j] = strdup(k->v[j]);
		for (int j = 0; j < 2; j++)
			k->want[j] = k->want[j] ? strdup(k->want[j]) : NULL;
	}
}

static void page_copy(Tab *n, const Tab *t)
{
	n->page = t->page;
	for (int i = 0; i < 6; i++)
		n->page.text[i] = t->page.text[i] ? strdup(t->page.text[i]) : NULL;
}

static void charts_copy(Tab *n, const Tab *t)
{
	n->nchart = t->nchart, n->chart = t->nchart ? grow(NULL, (size_t)t->nchart, 0, sizeof *n->chart) : NULL;
	for (int i = 0; i < t->nchart; i++)
		n->chart[i] = chart_copy(&t->chart[i]);
}

static Tab *tab_copy(const Tab *t)
{
	Tab *n = dup(t, sizeof *t);
	shown_copy(n, t), page_copy(n, t), charts_copy(n, t), tables_copy(n, t), conds_copy(n, t);
	n->pivot = dup(t->pivot, (size_t)t->npivot * sizeof *t->pivot);
	n->name = strdup(t->name);
	n->cw = dup(t->cw, (size_t)t->ncw * 2), n->rh = dup(t->rh, (size_t)t->nrh * 2), n->cst = dup(t->cst, (size_t)t->ncst * 2);
	n->merge = dup(t->merge, (size_t)t->nmerge * sizeof *t->merge);
	n->col = dup(t->col, (size_t)t->ncol * sizeof *t->col);
	for (int c = 0; c < n->ncol; c++) {
		Col *k = &n->col[c];
		k->dep = NULL, k->ndep = k->cdep = 0;
		k->b = dup(k->b, (size_t)k->nb * sizeof *k->b);
		for (int i = 0; i < k->nb; i++)
			if (k->b[i]) {
				Block *b = k->b[i] = dup(k->b[i], sizeof *b);
				b->s = dup(b->s, BLOCK * 4), b->f = dup(b->f, BLOCK * 4), b->st = dup(b->st, BLOCK * 2);
			}
	}
	return n;
}

int book_add_tab(Book *b, const char *name, int at)
{
	if (b->nslot == TABS_MAX)
		return -1;
	b->tab[b->nslot] = tab_new(name);
	at = at < 0 || at > b->ntab ? b->ntab : at;
	memmove(b->order + at + 1, b->order + at, (size_t)(b->ntab - at) * sizeof *b->order);
	b->order[at] = b->nslot, b->ntab++;
	return b->nslot++;
}

int book_find_tab(const Book *b, const char *name, size_t n)
{
	for (int i = 0; i < b->nslot; i++)
		if (b->tab[i] && strlen(b->tab[i]->name) == n && !strncasecmp(b->tab[i]->name, name, n))
			return i;
	return -1;
}

static long serials;

Book *book_new(void)
{
	Book *b = grow(NULL, 1, 0, sizeof *b);
	b->nsslot = b->nfslot = 1024, b->nstslot = 256;
	b->stslot = grow(NULL, b->nstslot, 0, sizeof *b->stslot);
	b->sslot = grow(NULL, b->nsslot, 0, 4), b->fslot = grow(NULL, b->nfslot, 0, 4);
	b->seed = 88172645463325252ull;
	b->id = b->serial = b->saved = b->base = ++serials;
	snprintf(b->font, sizeof b->font, "Liberation Sans");
	b->size = 20, b->fmt0 = 164;
	static const uint32_t theme[12] = {0x000000, 0xffffff, 0x1f497d, 0xeeece1, 0x4f81bd, 0xc0504d, 0x9bbb59, 0x8064a2, 0x4bacc6, 0xf79646, 0x0000ff, 0x800080};
	memcpy(b->theme, theme, sizeof theme);
	book_fmt(b, "");
	ROOM(b->style, b->nstyle, b->cstyle);
	b->style[0] = b->style[1] = (Style){0}, b->nstyle = 2;   /* (1 is plain too: a cell that's plain in a column that isn't) */
	return b;
}

static void undo_free(Undo *u);

void book_free(Book *b)
{
	if (!b)
		return;
	cells_stamp++;
	undo_free(b->undo), undo_free(b->redo), undo_free(b->now);
	for (int i = 0; i < b->nslot; i++)
		tab_free(b->tab[i]);
	for (uint32_t i = 0; i < b->nf; i++)
		free(b->f[i].code), free(b->f[i].text);
	for (uint32_t i = 0; i < b->ns; i++)
		free(b->str[i]);
	for (int i = 0; i < b->nfmt; i++)
		free(b->fmt[i]);
	for (int i = 0; i < b->nname; i++)
		free(b->name[i].name), free(b->name[i].def);
	for (int i = 0; i < b->nkeep; i++)
		free(b->keep[i].name), free(b->keep[i].type), free(b->keep[i].data);
	for (int i = 0; i < b->ngrad; i++)
		free(b->grad[i].stop);
	free(b->grad), free(b->keep), free(b->old_fmt), free(b->old_dxf), free(b->color), free(b->palette), free(b->named), free(b->names);
	free(b->fold), free(b->read), free(b->f), free(b->fslot), free(b->str), free(b->slen), free(b->sslot), free(b->style), free(b->stslot), free(b->fmt), free(b->name);
	free(b->run), free(b->wide), free(b->seg), free(b->stack), free(b->check), free(b->right), free(b);
}

/* ---------- cells ---------- */

static Block *make(Book *b, int r, int gc)
{
	Tab *t = b->tab[SLOT(gc)];
	int c = COL(gc), i = r >> 8;
	if (c >= t->ncol)
		t->col = grow(t->col, (size_t)c + 1, (size_t)t->ncol, sizeof *t->col), t->ncol = c + 1;
	Col *k = &t->col[c];
	if (i >= k->nb) {
		int n = i + 1 > k->nb * 2 ? i + 1 : k->nb * 2;
		k->b = grow(k->b, (size_t)n, (size_t)k->nb, sizeof *k->b), k->nb = n;
	}
	if (!k->b[i])
		k->b[i] = grow(NULL, 1, 0, sizeof(Block));
	if (r > t->maxrow)
		t->maxrow = r;
	if (c > t->maxcol)
		t->maxcol = c;
	return k->b[i];
}

long cells_stamp;

static void store(Block *b, int i, Val v)
{
	cells_stamp++;
	b->nnum += (v.t == T_NUM) - (b->t[i] == T_NUM);
	b->nerr += (v.t == T_ERR) - (b->t[i] == T_ERR);
	b->t[i] = v.t;
	b->v[i] = v.t == T_NUM ? v.d : 0;
	if (v.t > T_NUM && !b->s)
		b->s = grow(NULL, BLOCK, 0, 4);
	if (b->s)
		b->s[i] = v.t > T_NUM ? v.s : 0;
}

Val book_val(const Book *b, int gc, int r)
{
	const Block *k = block_at(b, r, gc);
	int i = r & 255;
	return !k ? (Val){0} : (Val){k->t[i], k->s ? k->s[i] : 0, k->v[i]};
}

Cell book_get(const Book *b, int gc, int r)
{
	const Block *k = block_at(b, r, gc);
	int i = r & 255;
	const Tab *t = gc < 0 ? NULL : b->tab[SLOT(gc)];
	uint16_t st = t && COL(gc) < t->ncst ? t->cst[COL(gc)] : 0;   /* (a column's look, where a cell hasn't its own) */
	return !k ? (Cell){{0}, 0, st} : (Cell){{k->t[i], k->s ? k->s[i] : 0, k->v[i]}, k->f ? k->f[i] : 0, k->st && k->st[i] ? k->st[i] : st};
}

static void touch(Book *s, int c, int lo, int hi);

static void segment(Book *s, int c, int lo, int hi)
{
	if (s->nseg && s->seg[s->nseg - 1].col == c && s->seg[s->nseg - 1].hi + 1 == lo) {
		s->seg[s->nseg - 1].hi = hi;
		return;
	}
	ROOM(s->seg, s->nseg, s->cseg);
	s->seg[s->nseg++] = (Seg){c, lo, hi};
}

void book_put_val(Book *b, int gc, int r, Val v)
{
	if (v.t == T_EMPTY && !block_at(b, r, gc))
		return;
	Block *k = make(b, r, gc);
	if (k->f && k->f[r & 255])
		k->f[r & 255] = 0, k->dirty[(r & 255) >> 6] &= ~(1ull << (r & 63)), k->off[(r & 255) >> 6] &= ~(1ull << (r & 63)), b->stale = 1;
	store(k, r & 255, v);
	touch(b, gc, r, r);
}

void book_put_formula(Book *b, int gc, int r, uint32_t f)
{
	Block *k = make(b, r, gc);
	if (!k->f)
		k->f = grow(NULL, BLOCK, 0, 4);
	k->f[r & 255] = f + 1;
	k->dirty[(r & 255) >> 6] |= 1ull << (r & 63);   /* (one we don't know: only looked at, its value stays) */
	b->stale = 1;
	touch(b, gc, r, r);
}

void book_put_off(Book *b, int gc, int r)
{
	make(b, r, gc)->off[(r & 255) >> 6] |= 1ull << (r & 63);
}

int book_old(const Book *b, int gc, int r)
{
	const Block *k = b->some_old ? block_at(b, r, gc) : NULL;
	int w = (r & 255) >> 6, i = r & 63;
	return !k ? 0 : k->off[w] >> i & 1 ? 1 : k->old[w] >> i & 1 ? 2 : 0;
}

void book_put_style(Book *b, int gc, int r, uint16_t st)
{
	const Tab *t = b->tab[SLOT(gc)];
	uint16_t under = COL(gc) < t->ncst ? t->cst[COL(gc)] : 0;
	Block *k = block_at(b, r, gc);
	if (st == under && (!k || !k->st || !k->st[r & 255]))
		return;
	if (!st && under)
		st = 1;
	k = make(b, r, gc);
	if (!k->st)
		k->st = grow(NULL, BLOCK, 0, 2);
	k->st[r & 255] = st;
}

/* ---------- what reads what ---------- */

static int by_lo(const void *a, const void *b)
{
	const Dep *x = a, *y = b;
	return (x->lo > y->lo) - (x->lo < y->lo);
}

/* (sorted by where they begin, each middle one knowing how far down its half reaches: what covers a row is found
   without looking at the rest) */
static int reach(Dep *d, int lo, int hi)
{
	if (lo > hi)
		return -1;
	int m = (lo + hi) / 2, l = reach(d, lo, m - 1), r = reach(d, m + 1, hi);
	d[m].max = d[m].hi;
	if (l > d[m].max)
		d[m].max = l;
	if (r > d[m].max)
		d[m].max = r;
	return d[m].max;
}

static int clampr(int64_t r) { return r < 0 ? 0 : r >= ROWS ? ROWS - 1 : (int)r; }

static Col *col_make(Book *b, int gc)
{
	Tab *t = b->tab[SLOT(gc)];
	int c = COL(gc);
	if (c >= t->ncol)
		t->col = grow(t->col, (size_t)c + 1, (size_t)t->ncol, sizeof *t->col), t->ncol = c + 1;
	return &t->col[c];
}

enum { D_ALL, D_REL };   /* (the whole run reads it; or each row its own, from a to b rows away) */

/* one of a run's references: which cells all of it reads there */
static void dep_of(Book *s, int run, const Op *o, const Op *p)
{
	Run u = s->run[run];
	int slot = o->n ? o->n - 1 : SLOT(u.col), here = COL(u.col);
	if (slot >= s->nslot || !s->tab[slot])
		return;
	int c0 = o->fl & ABS_C ? o->b : here + o->b, c1 = p->fl & ABS_C ? p->b : here + p->b;
	if (c0 > c1) {
		int t = c0;
		c0 = c1, c1 = t;
	}
	if (c0 < 0 || c1 >= COLS)
		return;
	int kind = D_ALL, a = o->a, b = p->a;
	int64_t lo = o->fl & ABS_R ? o->a : (int64_t)u.r0 + o->a, hi = o->fl & ABS_R ? o->a : (int64_t)u.r1 + o->a;
	int64_t lo2 = p->fl & ABS_R ? p->a : (int64_t)u.r0 + p->a, hi2 = p->fl & ABS_R ? p->a : (int64_t)u.r1 + p->a;
	if (!((o->fl | p->fl) & ABS_R)) {
		kind = D_REL;
		if (a > b) {
			int t = a;
			a = b, b = t;
		}
	}
	lo = lo < lo2 ? lo : lo2, hi = hi > hi2 ? hi : hi2;
	if (hi < 0 || lo >= ROWS)
		return;
	if (c1 - c0 > 64) {
		ROOM(s->wide, s->nwide, s->cwide);
		s->wide[s->nwide++] = (Wide){GC(slot, c0), GC(slot, c1), clampr(lo), clampr(hi), run};
		return;
	}
	for (int c = c0; c <= c1; c++) {
		Col *k = col_make(s, GC(slot, c));
		ROOM(k->dep, k->ndep, k->cdep);
		k->dep[k->ndep++] = (Dep){clampr(lo), clampr(hi), 0, run, kind, a, b};
	}
}

/* SUMIF(A1:A9, "x", C1) adds up C1:C9: what's past the range it's given, as far as the first goes, is read too */
static void dep_past(Book *s, int run, const Op *call)
{
	const Op *a = call - call->b, *z = a + (a->op == O_RANGE), *to = call - 1, *of = to - (to->op == O_RANGE2);
	if ((a->op != O_REF && a->op != O_RANGE) || (to->op != O_REF && to->op != O_RANGE2) || of <= z)
		return;
	Op end = *of;
	if ((a->fl ^ z->fl) & ABS_R)   /* (another height in each row) */
		end.a = ROWS - 1, end.fl |= ABS_R;
	else
		end.a += z->a - a->a;
	end.b = (a->fl ^ z->fl) & ABS_C ? COLS - 1 : end.b + z->b - a->b, end.fl |= (a->fl ^ z->fl) & ABS_C;
	if (end.a != to->a || end.b != to->b || (end.fl ^ to->fl) & (ABS_R | ABS_C))
		dep_of(s, run, of, &end);
}

static void runs_of(Book *s, int gc, const Col *k)
{
	int open = -1;
	for (int i = 0; i < k->nb; i++) {
		const Block *b = k->b[i];
		if (!b || !b->f) {
			open = -1;
			continue;
		}
		for (int j = 0; j < BLOCK; j++) {
			if (!b->f[j]) {
				open = -1;
				continue;
			}
			uint32_t f = b->f[j] - 1;
			if (open >= 0 && s->run[open].f == f) {
				s->run[open].r1 = i * BLOCK + j;
				continue;
			}
			ROOM(s->run, s->nrun, s->crun);
			open = s->nrun;
			s->run[s->nrun++] = (Run){gc, i * BLOCK + j, i * BLOCK + j, f};
		}
	}
}

static void deps_build(Book *s)
{
	s->nrun = s->nwide = 0;
	for (int t = 0; t < s->nslot; t++)
		for (int c = 0; s->tab[t] && c < s->tab[t]->ncol; c++) {
			s->tab[t]->col[c].ndep = 0;
			runs_of(s, GC(t, c), &s->tab[t]->col[c]);
		}
	for (int n = 0; n < s->nrun; n++) {
		const Formula *f = &s->f[s->run[n].f];
		for (int i = 0; i < f->n; i++) {
			const Op *o = &f->code[i];
			if (o->op == O_RANGE)
				dep_of(s, n, o, &f->code[++i]);
			else if (o->op == O_REF)
				dep_of(s, n, o, o);
			else if (o->op == O_CALL && o->b)
				dep_past(s, n, o);
		}
	}
	for (int t = 0; t < s->nslot; t++)
		for (int c = 0; s->tab[t] && c < s->tab[t]->ncol; c++) {
			Col *k = &s->tab[t]->col[c];
			if (k->ndep) {
				qsort(k->dep, (size_t)k->ndep, sizeof(Dep), by_lo);
				reach(k->dep, 0, k->ndep - 1);
			}
		}
	s->stale = 0;
}

/* rows lo to hi of a formula's column to be worked out again: those that weren't already, noted (and what reads them) */
static void dirty_rows(Book *s, int c, int lo, int hi)
{
	int a = -1, z = -1;
	for (int r = lo; r <= hi; r++) {
		Block *b = block_at(s, r, c);
		uint64_t *w = &b->dirty[(r & 255) >> 6], bit = 1ull << (r & 63);
		if (!(r & 63) && r + 63 <= hi && !*w) {   /* (64 at once) */
			*w = ~0ull;
			if (a < 0)
				a = r;
			r += 63, z = r;
			continue;
		}
		if (*w & bit)
			continue;
		*w |= bit;
		if (a < 0)
			a = r;
		z = r;
	}
	if (a >= 0) {
		ROOM(s->seg, s->nseg, s->cseg);
		s->seg[s->nseg++] = (Seg){c, a, z};
	}
}

static void readers_in(Book *s, int c, const Dep *dep, int lo, int hi, int i0, int i1)
{
	while (i0 <= i1) {
		int m = (i0 + i1) / 2;
		const Dep *d = &dep[m];
		if (d->max < lo)
			return;
		if (i0 < m)
			readers_in(s, c, dep, lo, hi, i0, m - 1);
		if (d->lo > hi)
			return;
		if (d->hi >= lo) {
			const Run *u = &s->run[d->run];
			int r0 = u->r0, r1 = u->r1;
			if (d->kind == D_REL) {
				int64_t f = (int64_t)lo - d->b, t = (int64_t)hi - d->a;
				r0 = f > r0 ? (int)f : r0, r1 = t < r1 ? (int)t : r1;
				if (u->col == c && d->a < 0 && r1 >= r0)   /* (each reads the one before it: all from here down) */
					r1 = u->r1;
			}
			if (r0 <= r1)
				dirty_rows(s, u->col, r0, r1);
		}
		i0 = m + 1;
	}
}

static void readers(Book *s, int c, int lo, int hi)
{
	const Tab *t = s->tab[SLOT(c)];
	if (t && COL(c) < t->ncol && t->col[COL(c)].ndep)
		readers_in(s, c, t->col[COL(c)].dep, lo, hi, 0, t->col[COL(c)].ndep - 1);
	for (int i = 0; i < s->nwide; i++) {
		const Wide *w = &s->wide[i];
		if (c >= w->c0 && c <= w->c1 && lo <= w->hi && hi >= w->lo)
			dirty_rows(s, s->run[w->run].col, s->run[w->run].r0, s->run[w->run].r1);
	}
}

static void touch(Book *s, int c, int lo, int hi)
{
	if (s->loading)
		return;
	if (s->stale) {   /* (what reads it isn't known yet: looked for when it's next worked out) */
		segment(s, c, lo, hi);
		return;
	}
	int from = s->nseg;
	readers(s, c, lo, hi);
	for (; from < s->nseg; from++) {
		Seg g = s->seg[from];
		readers(s, g.col, g.lo, g.hi);
	}
}

/* ---------- working it out ---------- */

void book_need(Book *s, int r, int gc)
{
	ROOM(s->stack, s->nstack, s->cstack);
	s->stack[s->nstack++] = (uint64_t)gc << 32 | (uint32_t)r;
}

static void work(Book *s, int r, int c)
{
	size_t base = s->nstack;
	book_need(s, r, c);
	while (s->nstack > base) {
		uint64_t at = s->stack[s->nstack - 1];
		int rr = (int)(uint32_t)at, cc = (int)(at >> 32), i = rr & 255;
		Block *b = block_at(s, rr, cc);
		uint64_t bit = 1ull << (i & 63);
		if (!b || !(b->dirty[i >> 6] & bit)) {
			s->nstack--;
			continue;
		}
		if (s->f[b->f[i] - 1].opaque) {   /* (it has the value it has: nobody waits for it, and it waits for nobody) */
			ROOM(s->check, s->ncheck, s->ccheck);
			s->check[s->ncheck++] = at;
			b->dirty[i >> 6] &= ~bit, s->nstack--;
			continue;
		}
		size_t here = s->nstack;
		int need = 0;
		b->wait[i >> 6] |= bit;
		Val v = formula_eval(s, &s->f[b->f[i] - 1], rr, cc, &need);
		if (need == 1 && s->nstack > here)
			continue;   /* (those it reads first, then it again) */
		if (need == 2) {   /* (all those waiting for it, round to it again) */
			for (s->nstack = here; s->nstack > base;) {
				uint64_t w = s->stack[--s->nstack];
				int wr = (int)(uint32_t)w, k = wr & 255;
				Block *q = block_at(s, wr, (int)(w >> 32));
				if (q && q->wait[k >> 6] >> (k & 63) & 1) {
					q->wait[k >> 6] &= ~(1ull << (k & 63)), q->dirty[k >> 6] &= ~(1ull << (k & 63));
					store(q, k, val_err(E_CIRC));
				}
				if (w == s->circle)
					break;
			}
			continue;
		}
		s->nstack = here - 1;
		b->wait[i >> 6] &= ~bit, b->dirty[i >> 6] &= ~bit;
		store(b, i, v);
		b->off[i >> 6] &= ~bit;
		s->worked++;
	}
}

/* ---------- formulas we don't know ----------
 * They keep the value their file has. It's right for what they read then: that's remembered, the two together, whichever cell
 * it's in (it may be moved, or copied), and it's out of date when they read something else. Undone, it's right again. */

static int right_has(const Book *s, uint64_t h, uint32_t *at)
{
	uint32_t i = (uint32_t)(h >> 7) & (s->nrslot - 1);
	for (; s->right[i] && s->right[i] != h; i = (i + 1) & (s->nrslot - 1))
		;
	*at = i;
	return s->right[i] == h;
}

static void right_add(Book *s, uint64_t h)
{
	uint32_t at;
	if (s->nright * 2 >= s->nrslot) {
		uint64_t *was = s->right;
		uint32_t n = s->nrslot;
		s->nrslot = n ? n * 2 : 64, s->right = grow(NULL, s->nrslot, 0, sizeof *s->right);
		for (uint32_t i = 0; i < n; i++)
			if (was[i])
				right_has(s, was[i], &at), s->right[at] = was[i];
		free(was);
	}
	if (!right_has(s, h, &at))
		s->right[at] = h, s->nright++;
}

static void checked(Book *s)
{
	static long looks;
	s->reading = ++looks;
	for (int i = 0; i < s->ncheck; i++) {
		int r = (int)(uint32_t)s->check[i], c = (int)(s->check[i] >> 32), w = (r & 255) >> 6;
		Block *b = block_at(s, r, c);
		uint64_t bit = 1ull << (r & 63);
		uint32_t at;
		const Formula *f = &s->f[b->f[r & 255] - 1];
		if (!f->n)   /* (what it reads can't be told: as its file says) */
			continue;
		Val v = book_val(s, c, r);
		uint64_t h[3] = {formula_reads(s, f, r, c), (uint64_t)v.t << 32 | v.s, 0};
		memcpy(&h[2], &v.d, sizeof v.d);
		uint64_t k = (hash(h, sizeof h) ^ hash(f->text, strlen(f->text)) * 31) | 1;
		if (s->fresh && !(b->off[w] & bit))
			right_add(s, k);
		else if (s->nright && right_has(s, k, &at))
			b->off[w] &= ~bit;
		else
			b->off[w] |= bit;
	}
	s->ncheck = 0;
}

/* all that reads those out of date, however far (nothing's to be worked out by now: the same marks serve to find them) */
static void spread(Book *s)
{
	int some = 0;
	for (int t = 0; t < s->nslot; t++)
		for (int c = 0; s->tab[t] && c < s->tab[t]->ncol; c++)
			for (int i = 0; i < s->tab[t]->col[c].nb; i++) {
				Block *b = s->tab[t]->col[c].b[i];
				for (int w = 0; b && b->f && w < 4; w++) {
					b->old[w] = b->off[w];
					for (uint64_t m = b->off[w]; m; m &= m - 1) {
						int r = i * BLOCK + w * 64 + __builtin_ctzll(m);
						readers(s, GC(t, c), r, r), some = 1;
					}
				}
			}
	for (int i = 0; i < s->nseg; i++) {   /* (this grows as it goes) */
		Seg g = s->seg[i];
		readers(s, g.col, g.lo, g.hi);
	}
	for (int i = 0; i < s->nseg; i++)
		for (int r = s->seg[i].lo; r <= s->seg[i].hi; r++) {
			Block *b = block_at(s, r, s->seg[i].col);
			uint64_t bit = b->dirty[(r & 255) >> 6] & 1ull << (r & 63);
			b->dirty[(r & 255) >> 6] &= ~bit, b->old[(r & 255) >> 6] |= bit;
		}
	s->nseg = 0, s->some_old = some;
}

static void again(Book *s, int subtotals)   /* (NOW, RAND: each time; SUBTOTAL: when rows are hidden, or shown) */
{
	for (int k = 0; k < s->nrun; k++)
		if (subtotals ? formula_subtotals(&s->f[s->run[k].f]) : s->f[s->run[k].f].always && !s->f[s->run[k].f].opaque) {
			int from = s->nseg;
			dirty_rows(s, s->run[k].col, s->run[k].r0, s->run[k].r1);
			for (; from < s->nseg; from++) {
				Seg g = s->seg[from];
				readers(s, g.col, g.lo, g.hi);
			}
		}
}

void book_recalc(Book *s)
{
	s->worked = 0;
	if (s->stale) {
		deps_build(s);
		for (int k = 0; k < s->nrun; k++) {   /* (what's to be done, and what reads that) */
			const Run u = s->run[k];
			for (int r = u.r0; r <= u.r1; r++) {
				const Block *b = block_at(s, r, u.col);
				if (b->dirty[(r & 255) >> 6] >> (r & 63) & 1)
					segment(s, u.col, r, r);
			}
		}
		for (int i = 0; i < s->nseg; i++) {   /* (the changed ones too: this grows as it goes) */
			Seg g = s->seg[i];
			readers(s, g.col, g.lo, g.hi);
		}
	}
	again(s, 0);
	if (s->hid_changed)
		again(s, 1), s->hid_changed = 0;
	for (int i = 0; i < s->nseg; i++)
		for (int r = s->seg[i].lo; r <= s->seg[i].hi; r++) {
			const Block *b = block_at(s, r, s->seg[i].col);
			if (b && b->dirty[(r & 255) >> 6] >> (r & 63) & 1)
				work(s, r, s->seg[i].col);
		}
	s->nseg = 0;
	if (s->nright || s->ncheck || s->some_old)
		checked(s), spread(s);
}

static void all_dirty(Book *s)
{
	cells_stamp++;
	for (int t = 0; t < s->nslot; t++)
		for (int c = 0; s->tab[t] && c < s->tab[t]->ncol; c++)
			for (int i = 0; i < s->tab[t]->col[c].nb; i++) {
				Block *b = s->tab[t]->col[c].b[i];
				for (int k = 0; b && b->f && k < BLOCK; k++)
					if (b->f[k])
						b->dirty[k >> 6] |= 1ull << (k & 63);
			}
	s->stale = 1;
}

void book_recalc_all(Book *s)
{
	all_dirty(s);
	book_recalc(s);
}

/* ---------- what was done, and undoing it ---------- */

enum { C_CELL, C_WIDTH, C_HEIGHT, C_COLUMN, C_SHOWN, C_PAGE, C_CHARTS, C_TABLES, C_CONDS, C_PIVOTS, C_KEEP, C_TAB, C_LOOKS, C_THERE, C_ORDER, C_NAME };
typedef struct { int kind, gc, r; Cell was; int size; Tab *tab; int *order, ntab; char *def; size_t n; } Change;
struct Undo { Undo *next; char what[80]; Change *c; int n, cap; long id; };

static void undo_free(Undo *u)
{
	while (u) {
		Undo *n = u->next;
		for (int i = 0; i < u->n; i++)
			tab_free(u->c[i].tab), free(u->c[i].order), free(u->c[i].def);
		free(u->c), free(u);
		u = n;
	}
}

static long last_change(const Book *b) { return b->undo ? b->undo->id : b->base; }
int book_changed(const Book *b) { return b->other || last_change(b) != b->saved; }
void book_saved(Book *b) { b->saved = last_change(b), b->other = 0; }
void book_touched(Book *b) { b->other = 1, b->serial = ++serials; }

void edit_begin(Book *b, const char *what)
{
	if (b->depth++)
		return;
	b->now = grow(NULL, 1, 0, sizeof *b->now);
	snprintf(b->now->what, sizeof b->now->what, "%s", what);
}

void edit_end(Book *b)
{
	if (--b->depth)
		return;
	Undo *u = b->now;
	b->now = NULL;
	if (!u->n) {
		undo_free(u);
		return;
	}
	undo_free(b->redo), b->redo = NULL;
	u->next = b->undo, b->undo = u, u->id = b->serial = ++serials;
	if (++b->nundo > 200) {   /* (the oldest forgotten) */
		Undo **p = &b->undo;
		for (int i = 0; i < 150; i++)
			p = &(*p)->next;
		b->base = (*p)->id;
		undo_free(*p);
		*p = NULL, b->nundo = 150;
	}
	book_recalc(b);
}

static Change *note(Book *b, int kind)
{
	ROOM(b->now->c, b->now->n, b->now->cap);
	Change *c = &b->now->c[b->now->n++];
	c->kind = kind;
	return c;
}

static Cell raw(const Book *b, int gc, int r)   /* (as it is itself: its column's look not showing through) */
{
	const Block *k = block_at(b, r, gc);
	int i = r & 255;
	return !k ? (Cell){0} : (Cell){{k->t[i], k->s ? k->s[i] : 0, k->v[i]}, k->f ? k->f[i] : 0, k->st ? k->st[i] : 0};
}

static void put(Book *b, int gc, int r, Cell c)
{
	if (c.f) {
		book_put_val(b, gc, r, c.v);
		book_put_formula(b, gc, r, c.f - 1);
	} else
		book_put_val(b, gc, r, c.v);
	Block *k = block_at(b, r, gc);
	if (c.st && !k)
		k = make(b, r, gc);
	if (k && (k->st || c.st)) {
		if (!k->st)
			k->st = grow(NULL, BLOCK, 0, 2);
		k->st[r & 255] = c.st;
	}
}

void edit_cell(Book *b, int gc, int r, Cell c)
{
	Cell was = raw(b, gc, r);
	if (was.f == c.f && was.st == c.st && was.v.t == c.v.t && was.v.s == c.v.s && was.v.d == c.v.d)
		return;
	Change *n = note(b, C_CELL);
	n->gc = gc, n->r = r, n->was = was;
	put(b, gc, r, c);
}

void edit_value(Book *b, int gc, int r, Val v)
{
	edit_cell(b, gc, r, (Cell){v, 0, raw(b, gc, r).st});
}

void edit_style(Book *b, int gc, int r, uint16_t st)
{
	Cell c = raw(b, gc, r);
	const Tab *t = b->tab[SLOT(gc)];
	uint16_t under = COL(gc) < t->ncst ? t->cst[COL(gc)] : 0;
	if (!c.st && st == under)
		return;
	c.st = !st && under ? 1 : st;
	edit_cell(b, gc, r, c);
}

static void size_put(uint16_t **p, int *n, int at, int v)
{
	if (at >= *n) {
		if (!v)
			return;
		int k = at + 1 > *n * 2 ? at + 1 : *n * 2;
		*p = grow(*p, (size_t)k, (size_t)*n, sizeof **p), *n = k;
	}
	(*p)[at] = (uint16_t)v;
}

void edit_width(Book *b, int slot, int col, int w)
{
	Tab *t = b->tab[slot];
	Change *c = note(b, C_WIDTH);
	c->gc = GC(slot, col), c->size = col < t->ncw ? t->cw[col] : 0;
	size_put(&t->cw, &t->ncw, col, w);
}

void edit_height(Book *b, int slot, int row, int h)
{
	Tab *t = b->tab[slot];
	Change *c = note(b, C_HEIGHT);
	c->gc = GC(slot, 0), c->r = row, c->size = row < t->nrh ? t->rh[row] : 0;
	size_put(&t->rh, &t->nrh, row, h);
}

void edit_column_style(Book *b, int slot, int col, uint16_t st)
{
	Tab *t = b->tab[slot];
	Change *c = note(b, C_COLUMN);
	c->gc = GC(slot, col), c->size = col < t->ncst ? t->cst[col] : 0;
	size_put(&t->cst, &t->ncst, col, st);
}

void edit_name(Book *b, int i, const char *def)
{
	Change *c = note(b, C_NAME);
	c->r = i, c->def = b->name[i].def;
	b->name[i].def = strdup(def);
}

/* names as formulas, each to be written again once what it reads has moved, or is called something else (-1: it isn't one we know) */
int name_at(const Book *b, int i)
{
	int t = b->name[i].tab;
	return GC(t >= 0 && t < b->nslot && b->tab[t] ? t : b->order[0], 0);
}
int64_t *names_read(Book *b)
{
	int64_t *f = grow(NULL, (size_t)b->nname + 1, 0, sizeof *f);
	for (int i = 0; i < b->nname; i++)
		f[i] = formula_compile(b, b->name[i].def, 0, name_at(b, i), D_XLSX);
	return f;
}

static void name_reads(Book *b, int i, int64_t f)   /* (it's for this now, written again if that isn't what it says. -1: left as it is) */
{
	char *d = f < 0 ? NULL : formula_text(b, (uint32_t)f, 0, name_at(b, i), D_XLSX);
	if (d && strcmp(d, b->name[i].def))
		edit_name(b, i, d);
	free(d);
}

void edit_hidden(Book *b, int slot)
{
	Change *c = note(b, C_SHOWN);
	c->gc = GC(slot, 0), c->tab = grow(NULL, 1, 0, sizeof *c->tab);
	shown_copy(c->tab, b->tab[slot]);
	b->hid_changed = 1;
}

void edit_page(Book *b, int slot)
{
	Change *c = note(b, C_PAGE);
	c->gc = GC(slot, 0), c->tab = grow(NULL, 1, 0, sizeof *c->tab);
	page_copy(c->tab, b->tab[slot]);
}

void edit_charts(Book *b, int slot)
{
	Change *c = note(b, C_CHARTS);
	c->gc = GC(slot, 0), c->tab = grow(NULL, 1, 0, sizeof *c->tab);
	charts_copy(c->tab, b->tab[slot]);
}

void edit_tables(Book *b, int slot)
{
	Change *c = note(b, C_TABLES);
	c->gc = GC(slot, 0), c->tab = grow(NULL, 1, 0, sizeof *c->tab);
	tables_copy(c->tab, b->tab[slot]);
}

void edit_conds(Book *b, int slot)
{
	Change *c = note(b, C_CONDS);
	c->gc = GC(slot, 0), c->tab = grow(NULL, 1, 0, sizeof *c->tab);
	conds_copy(c->tab, b->tab[slot]);
	cells_stamp++;
}

void edit_pivots(Book *b, int slot)
{
	Change *c = note(b, C_PIVOTS);
	Tab *t = b->tab[slot];
	c->gc = GC(slot, 0), c->tab = grow(NULL, 1, 0, sizeof *c->tab);
	c->tab->pivot = dup(t->pivot, (size_t)t->npivot * sizeof *t->pivot), c->tab->npivot = t->npivot;
}

void edit_keep(Book *b, int i, void *data, size_t n)
{
	Change *c = note(b, C_KEEP);
	Keep *k = &b->keep[i];
	c->gc = -1, c->r = i, c->def = (char *)k->data, c->n = k->n;
	k->data = data, k->n = n;
}

void edit_tab(Book *b, int slot)
{
	Change *c = note(b, C_TAB);
	c->gc = GC(slot, 0), c->tab = tab_copy(b->tab[slot]);
	b->stale = 1;
}

void edit_tab_looks(Book *b, int slot, const char *name, uint32_t color, int hidden)
{
	Tab *t = b->tab[slot];
	int64_t *f = b->nname && strcmp(name, t->name) ? names_read(b) : NULL;
	Change *c = note(b, C_LOOKS);
	c->gc = GC(slot, 0), c->def = t->name, c->size = (int)t->color, c->ntab = t->hidden;
	for (int i = 0; i < t->npivot; i++)
		t->pivot[i].renamed |= strcmp(name, t->name) != 0;
	t->name = strdup(name), t->color = color, t->hidden = hidden;
	for (int i = 0; f && i < b->nname; i++)   /* (names for places on it say the new one) */
		name_reads(b, i, f[i]);
	free(f);
}

/* a sheet there or not: what reads one that's gone is #REF!, until it's back */
static void there(Book *b, int slot, Tab *t)
{
	Change *c = note(b, C_THERE);
	c->gc = GC(slot, 0), c->tab = b->tab[slot];
	b->tab[slot] = t;
	all_dirty(b);
}

/* a sheet's copy: its tables are others, with names of their own, and its formulas read those */
static void tables_own(Book *b, const Tab *from, Tab *t, int slot)
{
	for (int i = 0; i < t->ntable; i++) {
		char *n = table_name_new(b, t, t->table[i].name);
		free(t->table[i].name), t->table[i].name = n, t->table[i].id = ++b->tables;
	}
	for (int c = 0; t->ntable && c < t->ncol; c++)
		for (int i = 0; i < t->col[c].nb; i++) {
			Block *k = t->col[c].b[i];
			for (int j = 0; k && k->f && j < BLOCK; j++)
				if (k->f[j])
					k->f[j] = (uint32_t)formula_copied(b, k->f[j] - 1, from, t, slot) + 1;
		}
	for (int i = 0; t->ntable && i < t->ncond; i++)
		for (int j = 0; j < 2; j++)
			if (t->cond[i].f[j])
				t->cond[i].f[j] = (uint32_t)formula_copied(b, t->cond[i].f[j] - 1, from, t, slot) + 1;
}

/* a formula of a sheet's copy, made again: the names it has are the copy's own now */
static uint32_t named_again(Book *b, uint32_t f, int r, int gc)
{
	int64_t g = -1;
	if (b->f[f].n) {
		char *t = formula_text(b, f, r, gc, D_XLSX);
		g = formula_compile(b, t, r, gc, D_XLSX | (b->f[f].array ? D_ARRAY : 0));
		free(t);
	}
	return g < 0 || b->f[g].opaque != b->f[f].opaque ? f : (uint32_t)g;
}

static void names_own(Book *b, int like, int slot)   /* (those that are only a sheet's: its copy has them too, for its own places) */
{
	Tab *t = b->tab[slot];
	int had = b->nname;
	for (int i = 0; i < had; i++) {
		if (b->name[i].tab != like || !strncmp(b->name[i].name, "_xlnm.", 6))
			continue;
		int64_t f = formula_compile(b, b->name[i].def, 0, GC(like, 0), D_XLSX);
		if (f >= 0)
			f = formula_copied(b, (uint32_t)f, b->tab[like], t, slot), f = formula_move(b, (uint32_t)f, 0, GC(like, 0), 0, GC(slot, 0), like, (Rect){0, 0, ROWS - 1, COLS - 1}, 0, 0, slot);
		b->name = grow(b->name, (size_t)b->nname + 1, (size_t)b->nname, sizeof *b->name);
		b->name[b->nname].name = strdup(b->name[i].name), b->name[b->nname].tab = slot;
		b->name[b->nname++].def = f < 0 ? strdup(b->name[i].def) : formula_text(b, (uint32_t)f, 0, GC(slot, 0), D_XLSX);
	}
	for (int c = 0; b->nname > had && c < t->ncol; c++)
		for (int i = 0; i < t->col[c].nb; i++) {
			Block *k = t->col[c].b[i];
			for (int j = 0; k && k->f && j < BLOCK; j++)
				if (k->f[j])
					k->f[j] = named_again(b, k->f[j] - 1, i * BLOCK + j, GC(slot, c)) + 1;
		}
	for (int i = 0, r, c; b->nname > had && i < t->ncond; i++) {
		Cond *k = &t->cond[i];
		cond_corner(k, &r, &c);
		for (int j = 0; j < 2 + k->nmark; j++) {
			uint32_t *f = j < 2 ? &k->f[j] : &k->mark[j - 2].f;
			if (*f)
				*f = named_again(b, *f - 1, r, GC(slot, c)) + 1;
		}
	}
}

int edit_add_tab(Book *b, const char *name, int at, int like)
{
	if (b->nslot == TABS_MAX)
		return -1;
	edit_order(b);
	Tab *t = like >= 0 ? tab_copy(b->tab[like]) : tab_new(name);
	if (like >= 0)
		free(t->name), t->name = strdup(name);
	int slot = b->nslot++;
	at = at < 0 || at > b->ntab ? b->ntab : at;
	memmove(b->order + at + 1, b->order + at, (size_t)(b->ntab - at) * sizeof *b->order);
	b->order[at] = slot, b->ntab++;
	if (like >= 0)
		tables_own(b, b->tab[like], t, slot), t->npivot = 0;   /* (a pivot table stays where it was: the copy has what it shows) */
	there(b, slot, t);
	if (like >= 0)
		names_own(b, like, slot);
	return slot;
}

void edit_remove_tab(Book *b, int slot)
{
	edit_order(b);
	int k = 0;
	for (int i = 0; i < b->ntab; i++)
		if (b->order[i] != slot)
			b->order[k++] = b->order[i];
	b->ntab = k;
	there(b, slot, NULL);
}

void edit_order(Book *b)
{
	Change *c = note(b, C_ORDER);
	c->order = dup(b->order, sizeof b->order), c->ntab = b->ntab;
	b->stale = 1;
}

/* one change taken back: it's then how to do it again */
static void back(Book *b, Change *c)
{
	cells_stamp++;
	Tab *t = c->gc < 0 ? NULL : b->tab[SLOT(c->gc)];
	switch (c->kind) {
	case C_CELL: {
		Cell now = raw(b, c->gc, c->r);
		put(b, c->gc, c->r, c->was);
		c->was = now;
		break;
	}
	case C_WIDTH: case C_HEIGHT: case C_COLUMN: {
		int at = c->kind == C_HEIGHT ? c->r : COL(c->gc), *n = c->kind == C_WIDTH ? &t->ncw : c->kind == C_HEIGHT ? &t->nrh : &t->ncst;
		uint16_t **p = c->kind == C_WIDTH ? &t->cw : c->kind == C_HEIGHT ? &t->rh : &t->cst;
		int now = at < *n ? (*p)[at] : 0;
		size_put(p, n, at, c->size);
		c->size = now;
		break;
	}
	case C_SHOWN: {
		Tab was = *c->tab, *o = c->tab;
		o->hid = t->hid, o->nhid = t->nhid, o->filter = t->filter, o->filtered = t->filtered, o->fc = t->fc, o->nfc = t->nfc;
		t->hid = was.hid, t->nhid = was.nhid, t->filter = was.filter, t->filtered = was.filtered, t->fc = was.fc, t->nfc = was.nfc;
		b->hid_changed = 1;
		break;
	}
	case C_PAGE: {
		Page was = t->page;
		t->page = c->tab->page, c->tab->page = was;
		break;
	}
	case C_CHARTS: {
		Chart *v = t->chart;
		int n = t->nchart;
		t->chart = c->tab->chart, t->nchart = c->tab->nchart, c->tab->chart = v, c->tab->nchart = n;
		break;
	}
	case C_TABLES: {
		Table *v = t->table;
		int n = t->ntable;
		t->table = c->tab->table, t->ntable = c->tab->ntable, c->tab->table = v, c->tab->ntable = n;
		break;
	}
	case C_CONDS: {
		Cond *v = t->cond;
		int n = t->ncond;
		t->cond = c->tab->cond, t->ncond = c->tab->ncond, c->tab->cond = v, c->tab->ncond = n;
		break;
	}
	case C_PIVOTS: {
		Pivot *v = t->pivot;
		int n = t->npivot;
		t->pivot = c->tab->pivot, t->npivot = c->tab->npivot, c->tab->pivot = v, c->tab->npivot = n;
		break;
	}
	case C_KEEP: {
		Keep *k = &b->keep[c->r];
		char *now = (char *)k->data;
		size_t n = k->n;
		k->data = (uint8_t *)c->def, k->n = c->n, c->def = now, c->n = n;
		break;
	}
	case C_TAB: {
		c->tab->r = t->r, c->tab->c = t->c, c->tab->ar = t->ar, c->tab->ac = t->ac, c->tab->top = t->top, c->tab->left = t->left;
		b->tab[SLOT(c->gc)] = c->tab, c->tab = t;
		all_dirty(b);
		break;
	}
	case C_LOOKS: {
		char *n = t->name;
		int co = (int)t->color, h = t->hidden;
		t->name = c->def, t->color = (uint32_t)c->size, t->hidden = c->ntab;
		c->def = n, c->size = co, c->ntab = h;
		break;
	}
	case C_THERE:
		b->tab[SLOT(c->gc)] = c->tab, c->tab = t;
		all_dirty(b);
		break;
	case C_ORDER: {
		int *now = dup(b->order, sizeof b->order), n = b->ntab;
		memcpy(b->order, c->order, sizeof b->order), b->ntab = c->ntab;
		free(c->order);
		c->order = now, c->ntab = n;
		all_dirty(b);
		break;
	}
	default: {
		char *now = b->name[c->r].def;
		b->name[c->r].def = c->def, c->def = now;
	}
	}
}

int book_undo(Book *b, int redo, int *slot, Rect *w)
{
	Undo **from = redo ? &b->redo : &b->undo, **to = redo ? &b->undo : &b->redo, *u = *from;
	if (!u)
		return 0;
	*from = u->next;
	*slot = -1, *w = (Rect){ROWS, COLS, -1, -1};
	for (int i = u->n - 1; i >= 0; i--) {
		Change *c = &u->c[i];
		back(b, c);
		if (c->kind < C_THERE && c->gc >= 0 && (*slot < 0 || c->kind == C_CELL))
			*slot = SLOT(c->gc);
		if (c->kind == C_CELL) {
			int k = COL(c->gc);
			w->r0 = c->r < w->r0 ? c->r : w->r0, w->r1 = c->r > w->r1 ? c->r : w->r1;
			w->c0 = k < w->c0 ? k : w->c0, w->c1 = k > w->c1 ? k : w->c1;
		}
	}
	for (int i = 0, j = u->n - 1; i < j; i++, j--) {   /* (done again in the order it was done) */
		Change t = u->c[i];
		u->c[i] = u->c[j], u->c[j] = t;
	}
	u->next = *to, *to = u;
	b->nundo += redo ? 1 : -1, b->serial = ++serials;
	book_recalc(b);
	return 1;
}

const char *book_undo_name(const Book *b, int redo, int n)
{
	const Undo *u = redo ? b->redo : b->undo;
	while (u && n--)
		u = u->next;
	return u ? u->what : NULL;
}

/* ---------- rows not shown, filters ---------- */

void hide_row(Tab *t, int r, int why, int on)
{
	int now = row_hidden(t, r);
	size_put(&t->hid, &t->nhid, r, on ? now | why : now & ~why);
}

FilterCol *filter_col(Tab *t, int c, int make)
{
	for (int i = 0; i < t->nfc; i++)
		if (t->fc[i].c == c)
			return &t->fc[i];
	if (!make)
		return NULL;
	t->fc = grow(t->fc, (size_t)t->nfc + 1, (size_t)t->nfc, sizeof *t->fc);
	t->fc[t->nfc].c = c;
	return &t->fc[t->nfc++];
}

void filter_col_clear(Tab *t, int c)
{
	int n = 0;
	for (int i = 0; i < t->nfc; i++)
		if (t->fc[i].c == c)
			filter_free(&t->fc[i]);
		else
			t->fc[n++] = t->fc[i];
	t->nfc = n;
}

void filter_col_value(FilterCol *k, const char *text, size_t n)
{
	if (!(k->n & (k->n - 1)))
		k->v = grow(k->v, (size_t)(k->n ? k->n * 2 : 1), (size_t)k->n, sizeof *k->v);
	k->v[k->n++] = strndup(text, n);
}

static int by_text(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }

/* a value as its filter's list has it: as it's shown */
static size_t shown(const Book *b, int gc, int r, char *out, size_t n)
{
	Cell k = book_get(b, gc, r);
	return k.v.t ? (size_t)fmt_value(b, k.v, b->fmt[b->style[k.st].fmt], out, n, NULL) : (*out = 0, 0);
}

void filter_run(Book *b, int slot)
{
	Tab *t = b->tab[slot];
	char s[1024], *p = s;
	for (int r = 0; r < t->nhid; r++)
		t->hid[r] &= (uint16_t)~HID_FILTER;
	for (int i = 0; i < t->nfc; i++)
		if (t->fc[i].n)
			qsort(t->fc[i].v, (size_t)t->fc[i].n, sizeof *t->fc[i].v, by_text);
	for (int r = t->filter.r0 + 1; t->filtered && t->nfc && r <= t->filter.r1; r++) {
		int out = 0;
		for (int i = 0; i < t->nfc && !out; i++) {
			const FilterCol *k = &t->fc[i];
			int gc = GC(slot, t->filter.c0 + k->c);
			if (k->want[0]) {
				Val v = book_val(b, gc, r);
				out = !val_meets(b, v, k->want[0]);
				if (k->want[1] && (k->either ? out : !out))
					out = !val_meets(b, v, k->want[1]);
			} else
				out = shown(b, gc, r, s, sizeof s) ? !(k->n && bsearch(&p, k->v, (size_t)k->n, sizeof *k->v, by_text)) : !k->blanks;
		}
		if (out)
			hide_row(t, r, HID_FILTER, 1);
	}
	b->hid_changed = 1;
}

void filter_loaded(Book *b, int slot)
{
	Tab *t = b->tab[slot];
	char s[1024];
	for (int i = 0; i < t->nfc; i++) {
		FilterCol *k = &t->fc[i];
		for (int r = t->filter.r0 + 1; k->odd && r <= t->filter.r1; r++)
			if (!row_hidden(t, r)) {
				size_t n = shown(b, GC(slot, t->filter.c0 + k->c), r, s, sizeof s);
				if (!n)
					k->blanks = 1;
				else if (!k->n || strcmp(k->v[k->n - 1], s))
					filter_col_value(k, s, n);
			}
		k->odd = 0;
	}
	for (int r = t->filter.r0 + 1; t->filtered && t->nfc && r <= t->filter.r1; r++)   /* (its file says only that they're hidden) */
		if (row_hidden(t, r))
			hide_row(t, r, HID_FILTER, 1), hide_row(t, r, HID_HAND, 0);
}

/* ---------- rows and columns put in, or taken out ---------- */

int moved(const Moves *m, int x, int as)
{
	int lo = 0, hi = m->ncut;
	if (!hi) {   /* (what goes to the sheet's end goes on doing so) */
		int most = m->rows ? ROWS : COLS;
		x += x < m->at ? 0 : m->n;
		return as == AS_LAST && x >= most ? most - 1 : x;
	}
	while (lo < hi) {   /* (how many of the cuts begin at x or before) */
		int k = (lo + hi) / 2;
		m->cut[k].at <= x ? (lo = k + 1) : (hi = k);
	}
	if (!lo)
		return x;
	const Cut *c = &m->cut[lo - 1];
	return x >= c->at + c->n ? x - c->before - c->n : as == AS_ONE ? -1 : c->at - c->before - (as == AS_LAST);
}

static void range_moved(const Moves *m, int *a, int *z)   /* (none of it left: z < a) */
{
	*a = moved(m, *a, AS_FIRST), *z = moved(m, *z, AS_LAST);
}

static void sizes_shift(uint16_t **p, int *n, const Moves *m, int max)
{
	if (!*n)
		return;
	int len = m->ncut || m->at >= *n ? *n : *n + m->n > max ? max : *n + m->n;
	uint16_t *q = grow(NULL, (size_t)len, 0, 2);
	for (int i = 0; i < *n; i++) {
		int to = moved(m, i, AS_ONE);
		if (to >= 0 && to < len)
			q[to] = (*p)[i];
	}
	free(*p);
	*p = q, *n = len;
}

static void block_free(Block *b) { free(b->s), free(b->f), free(b->st), free(b); }

static void shift(Book *b, int slot, const Moves *m)
{
	Tab *t = b->tab[slot];
	int rows = m->rows;
	int64_t *name = names_read(b);
	edit_tab(b, slot);
	b->loading++;   /* (nothing's looked for until it's all moved) */
	/* the formulas that read it: rewritten where they are (those in it as they'll be once moved) */
	for (int s = 0; s < b->nslot; s++)
		for (int c = 0; b->tab[s] && c < b->tab[s]->ncol; c++)
			for (int i = 0; i < b->tab[s]->col[c].nb; i++) {
				Block *k = b->tab[s]->col[c].b[i];
				for (int j = 0; k && k->f && j < BLOCK; j++) {
					if (!k->f[j])
						continue;
					int r = i * BLOCK + j, nr = s == slot && rows ? moved(m, r, AS_ONE) : r, nc = s == slot && !rows ? moved(m, c, AS_ONE) : c;
					if (nr < 0 || nc < 0 || nr >= ROWS || nc >= COLS)
						continue;
					int64_t f = formula_shift(b, k->f[j] - 1, r, GC(s, c), nr, GC(s, nc), slot, m);
					if (f < 0 || (uint32_t)f + 1 == k->f[j])
						continue;
					if (s == slot)
						k->f[j] = (uint32_t)f + 1;
					else {
						Cell q = raw(b, GC(s, c), r);
						q.f = (uint32_t)f + 1;
						edit_cell(b, GC(s, c), r, q);
					}
				}
			}
	int *last = rows ? &t->maxrow : &t->maxcol, end = moved(m, *last, AS_LAST);
	if (rows)
		for (int c = 0; c < t->ncol; c++) {
			if (!t->col[c].nb)
				continue;
			Col old = t->col[c];
			t->col[c].b = NULL, t->col[c].nb = 0;
			for (int i = 0; i < old.nb; i++) {
				Block *k = old.b[i];
				for (int j = 0; k && j < BLOCK; j++) {
					int to = moved(m, i * BLOCK + j, AS_ONE);
					Cell q = {{k->t[j], k->s ? k->s[j] : 0, k->v[j]}, k->f ? k->f[j] : 0, k->st ? k->st[j] : 0};
					if (to >= 0 && to < ROWS && (q.v.t || q.f || q.st))
						put(b, GC(slot, c), to, q);
				}
				if (k)
					block_free(k);
			}
			free(old.b);
		}
	else if (t->ncol) {
		int len = m->ncut || m->at >= t->ncol ? t->ncol : t->ncol + m->n > COLS ? COLS : t->ncol + m->n;
		Col *q = grow(NULL, (size_t)len, 0, sizeof *q);
		for (int c = 0; c < t->ncol; c++) {
			int to = moved(m, c, AS_ONE);
			if (to >= 0 && to < len) {
				q[to] = t->col[c];
				continue;
			}
			for (int i = 0; i < t->col[c].nb; i++)
				if (t->col[c].b[i])
					block_free(t->col[c].b[i]);
			free(t->col[c].b), free(t->col[c].dep);
		}
		free(t->col);
		t->col = q, t->ncol = len;
	}
	*last = end;
	if (rows)
		sizes_shift(&t->rh, &t->nrh, m, ROWS), sizes_shift(&t->hid, &t->nhid, m, ROWS);
	else
		sizes_shift(&t->cw, &t->ncw, m, COLS), sizes_shift(&t->cst, &t->ncst, m, COLS);
	for (int i = 0; i < b->nname; i++) {   /* (names for places: they follow too) */
		int64_t g = name[i] < 0 ? -1 : formula_shift(b, (uint32_t)name[i], 0, name_at(b, i), 0, name_at(b, i), slot, m);
		name_reads(b, i, g == name[i] ? -1 : g);
	}
	free(name);
	for (int s = 0; s < b->nslot; s++) {   /* (what charts show, wherever they are) */
		Tab *o = b->tab[s];
		int noted = s == slot;
		for (int i = 0; o && i < o->nchart; i++)
			for (int j = 0; j < o->chart[i].n; j++)
				for (int k = 0; k < 3; k++) {
					Series *e = &o->chart[i].s[j];
					Place *p = k == 0 ? &e->name : k == 1 ? &e->cats : &e->vals;
					if (p->slot != slot)
						continue;
					if (!noted)
						edit_charts(b, s), noted = 1;
					int *a = rows ? &p->q.r0 : &p->q.c0, *z = rows ? &p->q.r1 : &p->q.c1;
					range_moved(m, a, z);
					if (*z < *a)
						p->slot = -1;
				}
	}
	for (int i = 0; i < t->nchart; i++) {
		int *v = rows ? &t->chart[i].r : &t->chart[i].c;
		if (moved(m, *v, AS_ONE) < 0)
			*(rows ? &t->chart[i].y : &t->chart[i].x) = 0;
		*v = moved(m, *v, AS_FIRST);
	}
	conds_shift(b, slot, m);
	tables_shift(t, m);
	for (int i = 0; i < t->npivot; i++)
		range_moved(m, rows ? &t->pivot[i].q.r0 : &t->pivot[i].q.c0, rows ? &t->pivot[i].q.r1 : &t->pivot[i].q.c1);
	Page *pg = &t->page;
	int *pa = rows ? &pg->r0 : &pg->c0, *pz = rows ? &pg->r1 : &pg->c1, *aa = rows ? &pg->area.r0 : &pg->area.c0, *az = rows ? &pg->area.r1 : &pg->area.c1;
	if (*pa >= 0) {   /* (what's on every page) */
		range_moved(m, pa, pz);
		if (*pz < *pa)
			*pa = *pz = -1;
	}
	if (pg->area.r1 >= pg->area.r0 && pg->area.c1 >= pg->area.c0) {   /* (what's printed) */
		range_moved(m, aa, az);
		if (*az < *aa)
			pg->area = (Rect){0, 0, -1, -1};
	}
	if (t->filtered) {   /* (its headings, or all of its columns, taken out: it goes) */
		Rect *q = &t->filter;
		int was = q->c0, gone = rows && moved(m, q->r0, AS_ONE) < 0, kept = 0;
		range_moved(m, rows ? &q->r0 : &q->c0, rows ? &q->r1 : &q->c1);
		gone |= !rows && q->c1 < q->c0;
		for (int i = 0; i < t->nfc; i++) {
			int to = rows ? was + t->fc[i].c : moved(m, was + t->fc[i].c, AS_ONE);
			if (to < 0 || gone)
				filter_free(&t->fc[i]);
			else
				t->fc[i].c = to - q->c0, t->fc[kept++] = t->fc[i];
		}
		t->nfc = kept, t->filtered = !gone;
		for (int r = 0; gone && r < t->nhid; r++)
			t->hid[r] &= (uint16_t)~HID_FILTER;
	}
	int k = 0;
	for (int i = 0; i < t->nmerge; i++) {
		Rect q = t->merge[i];
		int *a = rows ? &q.r0 : &q.c0, *z = rows ? &q.r1 : &q.c1;
		range_moved(m, a, z);
		if (*a <= *z && (q.r1 > q.r0 || q.c1 > q.c0))
			t->merge[k++] = q;
	}
	t->nmerge = k;
	b->loading--;
	all_dirty(b);
}

void places_moved(Book *b, int slot, Rect q, int dr, int dc, int to)
{
	int64_t *name = names_read(b);
	for (int i = 0; i < b->nname; i++) {
		int64_t g = name[i] < 0 ? -1 : formula_move(b, (uint32_t)name[i], 0, name_at(b, i), 0, name_at(b, i), slot, q, dr, dc, to);
		name_reads(b, i, g == name[i] ? -1 : g);
	}
	free(name);
	for (int s = 0; s < b->nslot; s++) {
		Tab *t = b->tab[s];
		for (int i = 0, noted = 0; t && i < t->nchart; i++)
			for (int j = 0; j < 3 * t->chart[i].n; j++) {
				Series *e = &t->chart[i].s[j / 3];
				Place *p = j % 3 == 0 ? &e->name : j % 3 == 1 ? &e->cats : &e->vals;
				if (p->slot != slot || p->q.r0 < q.r0 || p->q.r1 > q.r1 || p->q.c0 < q.c0 || p->q.c1 > q.c1)
					continue;
				if (!noted)
					edit_charts(b, s), noted = 1;
				*p = (Place){to, {p->q.r0 + dr, p->q.c0 + dc, p->q.r1 + dr, p->q.c1 + dc}};
			}
	}
}

void edit_merges(Book *b, int slot, Rect q, const Rect *v, int n)
{
	Tab *t = b->tab[slot];
	int in = 0, cut = 0, k = 0;
	for (int i = 0; i < t->nmerge; i++) {
		const Rect m = t->merge[i];
		in += m.r0 >= q.r0 && m.r1 <= q.r1 && m.c0 >= q.c0 && m.c1 <= q.c1;
	}
	if (!in && !n)
		return;
	edit_tab(b, slot);
	for (int i = 0; i < t->nmerge; i++) {   /* (those only partly in it stay, the first of the list, and none of the new ones goes over them) */
		const Rect m = t->merge[i];
		if (m.r0 >= q.r0 && m.r1 <= q.r1 && m.c0 >= q.c0 && m.c1 <= q.c1)
			continue;
		t->merge[k++] = m;
		if (m.r1 >= q.r0 && m.r0 <= q.r1 && m.c1 >= q.c0 && m.c0 <= q.c1)
			t->merge[k - 1] = t->merge[cut], t->merge[cut++] = m;
	}
	t->merge = grow(t->merge, (size_t)(k + n) + 1, (size_t)k, sizeof *t->merge);
	for (int i = 0; i < n; i++) {
		int over = 0;
		for (int j = 0; j < cut && !over; j++)
			over = t->merge[j].r1 >= v[i].r0 && t->merge[j].r0 <= v[i].r1 && t->merge[j].c1 >= v[i].c0 && t->merge[j].c0 <= v[i].c1;
		if (!over)
			t->merge[k++] = v[i];
	}
	t->nmerge = k;
}

int over_end(const Book *b, int slot, int rows, int at, int n)
{
	const Tab *t = b->tab[slot];
	int from = imax(at, (rows ? ROWS : COLS) - n);
	if ((rows ? t->maxrow : t->maxcol) < from)
		return 0;
	for (int c = rows ? 0 : from; c < t->ncol; c++)
		for (int r = rows ? from : 0; r < t->col[c].nb * BLOCK; r++) {
			const Block *k = t->col[c].b[r >> 8];
			if (!k)
				r |= 255;
			else if (k->t[r & 255] || (k->f && k->f[r & 255]))
				return 1;
		}
	return 0;
}

void edit_insert(Book *b, int slot, int rows, int at, int n)
{
	if (n < 0)
		edit_remove(b, slot, rows, &(Cut){at, -n, 0}, 1);
	else
		shift(b, slot, &(Moves){.rows = rows, .at = at, .n = n});
}

void edit_remove(Book *b, int slot, int rows, Cut *cut, int ncut)
{
	for (int i = 0, out = 0; i < ncut; i++)
		cut[i].before = out, out += cut[i].n;
	shift(b, slot, &(Moves){.rows = rows, .cut = cut, .ncut = ncut});
}
