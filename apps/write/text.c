/* The document (text.h): its pools, its paragraphs, and undoing. */
#include "../../common/i18n.h"
#include "files.h"
#include "kept.h"
#include "util.h"

#include <ctype.h>
#include <fribidi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>

/* ---------- pools ---------- */

uint16_t doc_look(Doc *d, const Look *l)
{
	Look k;
	memset(&k, 0, sizeof k);   /* (its padding, and what's after the font's name: the same looks are the same bytes) */
	snprintf(k.font, sizeof k.font, "%s", l->font);
	k.size = l->size, k.flags = l->flags, k.color = l->color, k.back = l->back, k.link = l->link, k.pic = l->pic, k.field = l->field, k.drawn = l->drawn, k.note = l->note, k.pw = l->pw, k.ph = l->ph, k.rev = l->rev, k.kept = l->kept;
	for (int i = d->nlook - 1; i >= 0; i--)
		if (!memcmp(&d->look[i], &k, sizeof k))
			return (uint16_t)i;
	if (d->nlook == 65535)
		return 0;
	if (d->nlook == d->clook)
		d->look = grown(d->look, (size_t)(d->clook = d->clook ? d->clook * 2 : 32) * sizeof *d->look);
	d->look[d->nlook] = k;
	return (uint16_t)d->nlook++;
}

uint16_t doc_set(Doc *d, const Set *s)
{
	Set k;
	memset(&k, 0, sizeof k);
	k.left = s->left, k.right = s->right, k.first = s->first, k.before = s->before, k.after = s->after, k.line = s->line;
	k.spacing = s->spacing, k.align = s->align, k.rtl = s->rtl, k.keep = s->keep, k.whole = s->whole, k.breaks = s->breaks, k.tight = s->tight, k.level = s->level;
	k.list = s->list, k.style = s->style, k.fill = s->fill, k.rule = s->rule, k.ntab = s->ntab > MAX_TABS ? MAX_TABS : s->ntab;
	for (int i = 0; i < k.ntab; i++)
		k.tab[i].at = s->tab[i].at, k.tab[i].kind = s->tab[i].kind, k.tab[i].dots = s->tab[i].dots;
	for (int i = d->nset - 1; i >= 0; i--)
		if (!memcmp(&d->set[i], &k, sizeof k))
			return (uint16_t)i;
	if (d->nset == 65535)
		return 0;
	if (d->nset == d->cset)
		d->set = grown(d->set, (size_t)(d->cset = d->cset ? d->cset * 2 : 32) * sizeof *d->set);
	d->set[d->nset] = k;
	return (uint16_t)d->nset++;
}

uint32_t doc_word(Doc *d, const char *s)
{
	for (int i = 0; i < d->nword; i++)
		if (!strcmp(d->word[i], s))
			return (uint32_t)i;
	d->word = grown(d->word, (size_t)(d->nword + 1) * sizeof *d->word);
	if (!(d->word[d->nword] = strdup(s)))
		abort();
	return (uint32_t)d->nword++;
}

int doc_pic(Doc *d, const void *data, size_t n, const char *kind, int w, int h)
{
	for (int i = 0; i < d->npic; i++)
		if (d->pic[i].n == n && !memcmp(d->pic[i].data, data, n))
			return i + 1;
	if (d->npic == 65534)
		return 0;
	d->pic = grown(d->pic, (size_t)(d->npic + 1) * sizeof *d->pic);
	Pic *p = &d->pic[d->npic];
	*p = (Pic){.data = grown(NULL, n + 1), .n = n, .w = w, .h = h};
	memcpy(p->data, data, n);
	snprintf(p->kind, sizeof p->kind, "%s", kind);
	return ++d->npic;
}

int doc_list(Doc *d, const List *l)
{
	if (d->nlist == 65534)
		return 1;
	d->list = grown(d->list, (size_t)(d->nlist + 1) * sizeof *d->list);
	d->list[d->nlist] = *l;
	return ++d->nlist;
}

void list_usual(List *l, int kind)
{
	static const char *const dot[] = {"\xe2\x80\xa2", "\xe2\x97\xa6", "\xe2\x96\xaa"};
	static const uint8_t deep[2][3] = {{N_DECIMAL, N_LOWER, N_ROMAN}, {N_BIG_ROMAN, N_UPPER, N_DECIMAL}};
	memset(l, 0, sizeof *l);
	for (int i = 0; i < 9; i++) {
		ListLevel *v = &l->lv[i];
		v->kind = kind == N_BULLET || kind == N_NOTHING ? (uint8_t)kind : kind == N_BIG_ROMAN ? deep[1][i % 3] : i % 3 == 0 ? (uint8_t)kind : deep[0][i % 3 == 1 && kind == N_LOWER ? 0 : i % 3];
		v->left = 720 * (i + 1), v->hang = 360, v->from = 1;
		if (kind == N_BULLET)
			snprintf(v->text, sizeof v->text, "%s", dot[i % 3]);
		else
			snprintf(v->text, sizeof v->text, "%%%d%s", i + 1, v->kind == N_LOWER ? ")" : ".");
	}
}

Table *table_new(int rows, int cols, int width)
{
	Table *t = calloc(1, sizeof *t);
	if (!t)
		abort();
	t->rows = rows, t->cols = cols, t->line = 4, t->pad = 108;
	t->width = calloc((size_t)cols, sizeof *t->width), t->height = calloc((size_t)rows, sizeof *t->height), t->cell = calloc((size_t)rows * (size_t)cols, sizeof *t->cell);
	if (!t->width || !t->height || !t->cell)
		abort();
	for (int c = 0; c < cols; c++)
		t->width[c] = width * (c + 1) / cols - width * c / cols;
	for (int i = 0; i < rows * cols; i++)
		t->cell[i] = (CellLook){1, 1, 0, 0, AUTO_COLOR};
	return t;
}

Table *table_copy(const Table *t)
{
	Table *n = table_new(t->rows, t->cols, 0);
	int32_t *w = n->width, *h = n->height;
	CellLook *c = n->cell;
	memcpy(w, t->width, (size_t)t->cols * sizeof *w), memcpy(h, t->height, (size_t)t->rows * sizeof *h), memcpy(c, t->cell, (size_t)(t->rows * t->cols) * sizeof *c);
	*n = *t;
	n->width = w, n->height = h, n->cell = c;
	return n;
}

void table_free(Table *t)
{
	if (t)
		free(t->width), free(t->height), free(t->cell), free(t);
}

static Table *kept(Doc *d, Table *t)
{
	d->every = grown(d->every, (size_t)(d->nevery + 1) * sizeof *d->every);
	return d->every[d->nevery++] = t;
}

int doc_table(Doc *d, const Table *t)
{
	d->table = grown(d->table, (size_t)(d->ntable + 1) * sizeof *d->table);
	d->table[d->ntable] = kept(d, table_copy(t));
	return ++d->ntable;
}

static void drew(Doc *d, Drawn *w)   /* (it goes with the document, whatever becomes of it) */
{
	d->drew = grown(d->drew, (size_t)(d->ndrew + 1) * sizeof *d->drew);
	d->drew[d->ndrew++] = w;
}

int doc_drawn(Doc *d, Drawn *w)
{
	drew(d, w);
	if (d->ndrawn == 65534)
		return 0;
	d->drawn = grown(d->drawn, (size_t)(d->ndrawn + 1) * sizeof *d->drawn);
	d->drawn[d->ndrawn] = w;
	return ++d->ndrawn;
}

/* ---------- paragraphs ---------- */

void para_free(Para *p)
{
	free(p->t), free(p->run), free(p->laid);
	memset(p, 0, sizeof *p);
}

Para para_copy(const Para *p)
{
	Para q = *p;
	q.laid = NULL, q.cap = p->n + 1;
	q.t = grown(NULL, (size_t)q.cap);
	memcpy(q.t, p->t ? p->t : "", (size_t)p->n), q.t[p->n] = 0;
	q.run = p->nrun ? memcpy(grown(NULL, (size_t)p->nrun * sizeof *q.run), p->run, (size_t)p->nrun * sizeof *q.run) : NULL;
	return q;
}

static void stale(Para *p) { free(p->laid), p->laid = NULL; }

/* its runs put right: none empty, no two alike beside each other */
static void tidy(Para *p)
{
	int k = 0, from = 0;
	for (int i = 0; i < p->nrun; i++) {
		Run r = p->run[i];
		if (r.end <= from)
			continue;
		if (k && p->run[k - 1].look == r.look)
			p->run[k - 1].end = r.end;
		else
			p->run[k++] = r;
		from = r.end;
	}
	p->nrun = k;
}

static int run_at(const Para *p, int at)   /* (the run the character there is in) */
{
	int a = 0, z = p->nrun;
	while (a < z) {
		int m = (a + z) / 2;
		if (p->run[m].end <= at)
			a = m + 1;
		else
			z = m;
	}
	return a;
}

uint16_t para_look_at(const Para *p, int at)
{
	int i = run_at(p, at);
	return !p->nrun ? p->look : p->run[i < p->nrun ? i : p->nrun - 1].look;
}

void para_put(Para *p, int at, const char *s, int n, uint16_t look)
{
	if (n <= 0)
		return;
	if (p->n + n + 1 > p->cap)
		p->t = grown(p->t, (size_t)(p->cap = (p->n + n + 16) * 3 / 2));
	memmove(p->t + at + n, p->t + at, (size_t)(p->n - at));
	memcpy(p->t + at, s, (size_t)n);
	int i = run_at(p, at), from = i ? p->run[i - 1].end : 0, in = i < p->nrun && from < at;   /* (in: in the middle of a run, which it cuts) */
	p->run = grown(p->run, (size_t)(p->nrun + 2) * sizeof *p->run);
	int more = in ? 2 : 1;
	memmove(p->run + i + more, p->run + i, (size_t)(p->nrun - i) * sizeof *p->run);
	if (in)
		p->run[i++].end = at;
	p->run[i] = (Run){at + n, look};
	p->nrun += more;
	for (int k = i + 1; k < p->nrun; k++)
		p->run[k].end += n;
	p->n += n, p->t[p->n] = 0;
	tidy(p), stale(p);
}

void para_add(Para *p, const char *s, int n, uint16_t look) { para_put(p, p->n, s, n, look); }

void para_cut(Para *p, int a, int z)
{
	if (z <= a)
		return;
	if (z - a == p->n)
		p->look = para_look_at(p, a);
	memmove(p->t + a, p->t + z, (size_t)(p->n - z));
	p->n -= z - a, p->t[p->n] = 0;
	for (int i = 0; i < p->nrun; i++)
		p->run[i].end = p->run[i].end >= z ? p->run[i].end - (z - a) : p->run[i].end > a ? a : p->run[i].end;
	tidy(p), stale(p);
}

void para_look(Para *p, int a, int z, uint16_t look)
{
	if (z <= a)
		return;
	Run *r = grown(NULL, (size_t)(p->nrun + 3) * sizeof *r);
	int n = 0, from = 0, done = 0;
	for (int i = 0; i < p->nrun; from = p->run[i++].end) {
		int e = p->run[i].end;
		if (from < a)
			r[n++] = (Run){e < a ? e : a, p->run[i].look};
		if (!done && e >= a && from <= a)
			r[n++] = (Run){z, look}, done = 1;
		if (e > z)
			r[n++] = (Run){e, p->run[i].look};
	}
	free(p->run);
	p->run = r, p->nrun = n;
	tidy(p), stale(p);
}

static void room(Text *t, int n)
{
	if (n > t->cap)
		t->p = grown(t->p, (size_t)(t->cap = n + n / 2 + 16) * sizeof *t->p);
}

Para *text_push(Text *t)
{
	room(t, t->n + 1);
	Para *p = &t->p[t->n++];
	memset(p, 0, sizeof *p);
	p->t = grown(NULL, (size_t)(p->cap = 1)), *p->t = 0;
	return p;
}

Para *text_add(Text *t, Para p)
{
	room(t, t->n + 1);
	t->p[t->n] = p;
	return &t->p[t->n++];
}

void para_join(Para *to, const Para *p)
{
	for (int r = 0, a = 0; r < p->nrun; a = p->run[r++].end)
		para_add(to, p->t + a, p->run[r].end - a, p->run[r].look);
}

void text_clear(Text *t)
{
	for (int i = 0; i < t->n; i++)
		para_free(&t->p[i]);
	free(t->p);
	memset(t, 0, sizeof *t);
}

/* ---------- the document ---------- */

Style *doc_style(Doc *d, const char *name, const char *id)
{
	d->style = grown(d->style, (size_t)(d->nstyle + 1) * sizeof *d->style);
	Style *s = &d->style[d->nstyle++];
	memset(s, 0, sizeof *s);
	text_whole(s->name, sizeof s->name, name, strlen(name)), text_whole(s->id, sizeof s->id, id, strlen(id));
	s->look = (Look){.size = 22, .color = AUTO_COLOR, .back = AUTO_COLOR};
	s->set = (Set){.line = 240, .fill = AUTO_COLOR, .rule = AUTO_COLOR, .style = (uint16_t)(d->nstyle - 1)};
	return s;
}

void doc_styles(Doc *d, const char *font)
{
	static const struct { const char *name, *id; int size, before, after, outline; unsigned flags; uint32_t color; } usual[] = {
		{N_("Normal"), "Normal", 22, 0, 160, 0, 0, AUTO_COLOR}, {N_("Title"), "Title", 52, 0, 120, 0, 0, 0x1f3864}, {N_("Subtitle"), "Subtitle", 28, 0, 200, 0, 0, 0x595959},
		{N_("Heading 1"), "Heading1", 32, 320, 120, 1, L_BOLD, 0x1f3864}, {N_("Heading 2"), "Heading2", 27, 240, 80, 2, L_BOLD, 0x2f5496}, {N_("Heading 3"), "Heading3", 24, 200, 60, 3, L_BOLD, 0x2f5496},
		{N_("Heading 4"), "Heading4", 22, 160, 40, 4, L_BOLD | L_ITALIC, 0x2f5496}, {N_("Quote"), "Quote", 22, 160, 160, 0, L_ITALIC, 0x404040}};
	d->nstyle = 0;
	for (size_t i = 0; i < sizeof usual / sizeof *usual; i++) {
		Style *s = doc_style(d, usual[i].name, usual[i].id);
		snprintf(s->look.font, sizeof s->look.font, "%s", font);
		s->look.size = (uint16_t)usual[i].size, s->look.flags = (uint16_t)usual[i].flags, s->look.color = usual[i].color;
		s->set.before = usual[i].before, s->set.after = usual[i].after, s->set.keep = usual[i].outline > 0, s->outline = usual[i].outline;
		s->set.line = i == ST_NORMAL || i == ST_QUOTE ? 259 : 240;
		if (i == ST_QUOTE)
			s->set.left = s->set.right = 720;
	}
}

Doc *doc_new(void)
{
	Doc *d = calloc(1, sizeof *d);
	if (!d)
		abort();
	d->text = grown(NULL, TEXTS * sizeof *d->text), d->ntext = TEXTS;
	memset(d->text, 0, TEXTS * sizeof *d->text);
	doc_word(d, "");
	doc_styles(d, "Liberation Sans");
	d->notes[0] = N_DECIMAL, d->notes[1] = N_ROMAN;
	d->page = (Sheet){595.3, 841.9, 72, 72, 72, 72, 36, 36, 0, 0, 0};
	for (int i = 0; i < TEXTS; i++) {
		Para *p = text_push(&d->text[i]);
		Set s = d->style[ST_NORMAL].set;
		if (i != BODY)
			s.after = 0, s.line = 240;
		p->look = doc_look(d, &d->style[ST_NORMAL].look), p->set = doc_set(d, &s);
	}
	return d;
}

int text_filled(const Doc *d, int text) { return d->text[text].n > 1 || d->text[text].p[0].n; }

void doc_free(Doc *d)
{
	if (!d)
		return;
	doc_forget(d);
	for (int i = 0; i < d->ntext; i++)
		text_clear(&d->text[i]);
	for (int i = 0; i < d->ndrew; i++)
		drawn_free(d->drew[i]);
	for (int i = 0; i < d->nevery; i++)
		table_free(d->every[i]);
	for (int i = 0; i < d->npic; i++)
		free(d->pic[i].data), free(d->pic[i].px);
	for (int i = 0; i < d->nword; i++)
		free(d->word[i]);
	for (int i = 0; i < d->nkept; i++)
		kept_drop(d->kept[i]);
	free(d->kept), free(d->look), free(d->set), free(d->style), free(d->list), free(d->table), free(d->every), free(d->pic), free(d->word), free(d->text), free(d->drawn), free(d->drew), free(d->note), free(d->rev), free(d);
}

/* ---------- changes ---------- */

/* one part of a step: paragraphs as they were, and how many are there in their place now; or a table, a shape, the page, a style */
enum { K_TEXT, K_TABLE, K_DRAWN, K_PAGE, K_STYLE };
typedef struct Part { struct Part *next; int kind, text, from, now, n; Para *p; Table *t; Drawn *w; Sheet page; Style *style; } Part;
struct Step { Step *next; Part *part; const char *what; int text; Pos at; long id; };   /* (id: no two the same, and another when more is joined to it) */
static long ids;

static void part_free(Part *q)
{
	for (int i = 0; i < q->n; i++)
		para_free(&q->p[i]);
	free(q->p), free(q->style), free(q);
}

static void steps_free(Step **s)
{
	while (*s) {
		Step *k = *s;
		*s = k->next;
		for (Part *q; (q = k->part);)
			k->part = q->next, part_free(q);
		free(k);
	}
}

void doc_forget(Doc *d) { steps_free(&d->undo), steps_free(&d->redo); }

static int joining;
void edit_join(Doc *d) { joining = d->undo != NULL; }

void edit_begin(Doc *d, const char *what)
{
	if (d->depth++)
		return;
	d->edits++;
	if (joining && d->undo && d->undo->what == what) {
		joining = 0, d->undo->id = ++ids;
		steps_free(&d->redo);
		return;
	}
	joining = 0;
	Step *s = calloc(1, sizeof *s);
	if (!s)
		abort();
	s->what = what, s->text = -1, s->id = ++ids, s->next = d->undo, d->undo = s;
}

void edit_end(Doc *d)
{
	if (--d->depth)
		return;
	d->edits++;   /* (it may have been laid out in the middle of it) */
	if (d->undo && !d->undo->part) {   /* (nothing came of it) */
		Step *s = d->undo;
		d->undo = s->next;
		free(s);
	}
}

static Part *part(Doc *d, int kind)
{
	Part *q = calloc(1, sizeof *q);
	if (!q)
		abort();
	steps_free(&d->redo);
	q->kind = kind, q->next = d->undo->part, d->undo->part = q;
	return q;
}

static void noted(Doc *d, int text, int from)
{
	if (d->undo->text < 0)
		d->undo->text = text, d->undo->at = (Pos){from, 0};
}

void edit_keep(Doc *d, int text, int from, int n)
{
	Part *q = d->undo->part;
	noted(d, text, from);
	if (q && q->kind == K_TEXT && q->text == text && from >= q->from && from + n <= q->from + q->now && q->n == q->now) {   /* (they're kept already) */
		for (int i = from; i < from + n; i++)
			stale(&d->text[text].p[i]);
		return;
	}
	q = part(d, K_TEXT);
	q->text = text, q->from = from, q->now = q->n = n;
	q->p = grown(NULL, (size_t)(n ? n : 1) * sizeof *q->p);
	for (int i = 0; i < n; i++)
		q->p[i] = para_copy(&d->text[text].p[from + i]), stale(&d->text[text].p[from + i]);
}

static void put_there(Text *t, int from, int gone, const Para *in, int nin)
{
	room(t, t->n - gone + nin);
	memmove(t->p + from + nin, t->p + from + gone, (size_t)(t->n - from - gone) * sizeof *t->p);
	if (nin)
		memcpy(t->p + from, in, (size_t)nin * sizeof *in);
	t->n += nin - gone;
}

void edit_swap(Doc *d, int text, int from, int gone, Para *in, int nin)
{
	Text *t = &d->text[text];
	Part *q = part(d, K_TEXT);
	noted(d, text, from);
	q->text = text, q->from = from, q->n = gone, q->now = nin;
	q->p = grown(NULL, (size_t)(gone ? gone : 1) * sizeof *q->p);
	memcpy(q->p, t->p + from, (size_t)gone * sizeof *q->p);
	put_there(t, from, gone, in, nin);
}

void edit_table(Doc *d, int table, Table *t)
{
	Part *q = part(d, K_TABLE);
	q->from = table - 1, q->t = d->table[table - 1];
	d->table[table - 1] = kept(d, t);
}

void edit_drawn(Doc *d, int drawn, Drawn *w)
{
	Part *q = part(d, K_DRAWN);
	q->from = drawn - 1, q->w = d->drawn[drawn - 1];
	drew(d, w), d->drawn[drawn - 1] = w;
}

void edit_page(Doc *d) { part(d, K_PAGE)->page = d->page; }

void edit_style(Doc *d, int style)
{
	Part *q = part(d, K_STYLE);
	q->from = style;
	q->style = memcpy(grown(NULL, sizeof *q->style), &d->style[style], sizeof *q->style);
}

int doc_undo(Doc *d, int redo, int *text, Pos *at)
{
	Step **from = redo ? &d->redo : &d->undo, **to = redo ? &d->undo : &d->redo, *s = *from;
	if (!s)
		return 0;
	*from = s->next, s->next = *to, *to = s;
	Part *back = NULL;
	for (Part *q; (q = s->part);) {   /* (the last thing done first; and each as it is now kept, for going the other way) */
		s->part = q->next, q->next = back, back = q;
		if (q->kind == K_TEXT) {
			Text *t = &d->text[q->text];
			Para *was = grown(NULL, (size_t)(q->now ? q->now : 1) * sizeof *was);
			memcpy(was, t->p + q->from, (size_t)q->now * sizeof *was);
			put_there(t, q->from, q->now, q->p, q->n);
			free(q->p);
			int n = q->n;
			q->p = was, q->n = q->now, q->now = n;
		} else if (q->kind == K_TABLE) {
			Table *t = d->table[q->from];
			d->table[q->from] = q->t, q->t = t;
		} else if (q->kind == K_DRAWN) {
			Drawn *w = d->drawn[q->from];
			d->drawn[q->from] = q->w, q->w = w;
		} else if (q->kind == K_PAGE) {
			Sheet p = d->page;
			d->page = q->page, q->page = p;
		} else {
			Style k = d->style[q->from];
			d->style[q->from] = *q->style, *q->style = k;
		}
	}
	s->part = back;
	d->edits++;
	joining = 0;
	*text = s->text < 0 ? BODY : s->text, *at = s->text < 0 ? (Pos){0, 0} : s->at;
	if (at->p >= d->text[*text].n)
		at->p = d->text[*text].n - 1;
	return 1;
}

const char *doc_undo_name(const Doc *d, int redo, int i)
{
	const Step *s = redo ? d->redo : d->undo;
	while (s && i--)
		s = s->next;
	return s ? s->what : NULL;
}

int doc_changed(const Doc *d) { return d->saved != (d->undo ? d->undo->id : 0); }
void doc_saved(Doc *d, int yes) { d->saved = !yes ? -1 : d->undo ? d->undo->id : 0; }

/* ---------- typing and deleting ---------- */

Pos text_insert(Doc *d, int text, Pos at, const char *s, int n, uint16_t look)
{
	const char *e = memchr(s, '\n', (size_t)n);
	Para *p = &d->text[text].p[at.p];
	const uint16_t rev = rev_now(d, 0), plain = look_rev(d, look, 0);
	look = look_rev(d, look, rev);
	if (!e) {
		edit_keep(d, text, at.p, 1);
		para_put(p, at.at, s, n, look);
		p->look = plain;
		return (Pos){at.p, at.at + n};
	}
	int k = 1, m = 0;
	Set rest = d->set[p->set];   /* (only the first of them begins a page) */
	rest.breaks = 0;
	for (const char *q = s; (q = memchr(q, '\n', (size_t)(s + n - q))); q++)
		k++;
	Para *in = calloc((size_t)k, sizeof *in);
	if (!in)
		abort();
	for (const char *q = s;; q = e + 1) {
		e = memchr(q, '\n', (size_t)(s + n - q));
		in[m] = para_copy(p);
		if (m)
			para_cut(&in[m], 0, at.at);
		if (m || e)
			para_cut(&in[m], m ? 0 : at.at, m && !e ? 0 : in[m].n);
		if (m)
			in[m].look = plain, in[m].set = doc_set(d, &rest);
		if (e)   /* (its end is a new one; the last's is the one there was) */
			in[m].rev = rev, in[m].other = 0;
		para_put(&in[m], m ? 0 : at.at, q, (int)((e ? e : s + n) - q), look);
		m++;
		if (!e) {
			at = (Pos){at.p + k - 1, (int)(s + n - q)};
			break;
		}
	}
	edit_swap(d, text, at.p - k + 1, 1, in, k);
	free(in);
	return at;
}

/* what's from a to b out. Cells stay, emptied, unless all of a table is in it */
Pos text_delete(Doc *d, int text, Pos a, Pos b)
{
	Text *t = &d->text[text];
	if (pos_cmp(a, b) >= 0)
		return a;
	if (d->tracking)
		return rev_delete(d, text, a, b);
	if (a.p == b.p) {
		edit_keep(d, text, a.p, 1);
		para_cut(&t->p[a.p], a.at, b.at);
		return a;
	}
	Para *in = calloc((size_t)(b.p - a.p + 2), sizeof *in);
	if (!in)
		abort();
	int m = 0;
	const Para *pa = &t->p[a.p], *pb = &t->p[b.p];
	int same = pa->table == pb->table && pa->row == pb->row && pa->col == pb->col;
	in[m] = para_copy(pa), para_cut(&in[m], a.at, in[m].n), m++;
	for (int i = a.p + 1; i <= b.p; i++) {
		const Para *q = &t->p[i], *last = i > a.p + 1 ? &t->p[i - 1] : pa;
		int begins = q->table && (q->table != last->table || q->row != last->row || q->col != last->col), whole = 0;
		if (q->table && q->table != pa->table && q->table != pb->table) {   /* (a table that begins and ends in it) */
			whole = 1;
			begins = 0;
		}
		if (i == b.p) {
			Para r = para_copy(q);
			para_cut(&r, 0, b.at);
			if (same || (!pa->table && !pb->table)) {   /* (joined to the first) */
				if (!in[0].n && r.n)
					in[0].look = r.look;
				para_join(&in[0], &r);
				in[0].rev = r.rev, in[0].other = r.other, para_free(&r);
			} else
				in[m++] = r;
		} else if (begins && !whole)
			in[m] = para_copy(q), para_cut(&in[m], 0, in[m].n), m++;
	}
	edit_swap(d, text, a.p, b.p - a.p + 1, in, m);
	free(in);
	return a;
}

/* ---------- characters ---------- */

uint32_t utf8_get(const char *s, int n, int *len)
{
	unsigned char c = n > 0 ? (unsigned char)*s : 0;
	int k = c < 0x80 ? 1 : c >> 5 == 6 ? 2 : c >> 4 == 14 ? 3 : c >> 3 == 30 ? 4 : 1;
	uint32_t v = k == 1 ? c : c & (0x7fu >> k);
	for (int i = 1; i < k; i++) {
		if (i >= n || ((unsigned char)s[i] & 0xc0) != 0x80)
			return *len = i, 0xfffd;
		v = v << 6 | ((unsigned char)s[i] & 63);
	}
	return *len = k, v;
}

static int mark(uint32_t c)   /* (it goes with the letter before it) */
{
	if (c < 0x300)
		return 0;
	int o = c >= 0x900 && c < 0xe00 ? (int)c & 0x7f : -1;   /* (India's vowel signs, in the same places of each of its scripts; Sinhala's in its own) */
	return c == 0x200d || (c >= 0x1f3fb && c <= 0x1f3ff) || (o >= 0x3e && o < 0x4e) || o == 2 || o == 3 || o == 0x57 || (c >= 0xdcf && c < 0xde0) || fribidi_get_bidi_type(c) == FRIBIDI_TYPE_NSM;
}

static int flag_half(uint32_t c) { return c >= 0x1f1e6 && c < 0x1f200; }

/* where the character before `at` begins, by itself */
static int char_before(const char *t, int at)
{
	do
		at--;
	while (at > 0 && ((unsigned char)t[at] & 0xc0) == 0x80);
	return at;
}

int on_char(const char *t, int n, int at, int back)
{
	int l;
	if (back) {
		uint32_t c = 0;
		while (at > 0) {
			at = char_before(t, at);
			if (!mark(c = utf8_get(t + at, n - at, &l)) && !(at > 2 && !memcmp(t + at - 3, "\xe2\x80\x8d", 3)))   /* (one joined to it: with it) */
				break;
		}
		if (flag_half(c)) {   /* (a flag is two of them: which of its two this is, by how many come before) */
			int before = 0;
			for (int q = at; q > 0 && flag_half(utf8_get(t + (q = char_before(t, q)), n, &l));)
				before++;
			at = before & 1 ? char_before(t, at) : at;
		}
		return at;
	}
	if (at >= n)
		return n;
	uint32_t c = utf8_get(t + at, n - at, &l), joined;
	at += l;
	if (flag_half(c) && at < n && flag_half(utf8_get(t + at, n - at, &l)))
		at += l;
	while (at < n && (joined = c, mark(c = utf8_get(t + at, n - at, &l)) || joined == 0x200d))
		at += l;
	return at;
}

/* ---------- words ---------- */

static int alnum(const char *t, int n, int at)
{
	int l;
	uint32_t c = utf8_get(t + at, n - at, &l);
	return iswalnum((wint_t)c) || c == '_' || c == '\'' || c == 0x2019 || (c >= 0x300 && c < 0x370);
}

int word_back(const Para *q, int at)
{
	at = on_char(q->t, q->n, at, 1);
	while (at > 0 && isspace((unsigned char)q->t[at]))
		at = on_char(q->t, q->n, at, 1);
	int kind = alnum(q->t, q->n, at);
	while (at > 0) {
		int b = on_char(q->t, q->n, at, 1);
		if (isspace((unsigned char)q->t[b]) || alnum(q->t, q->n, b) != kind)
			break;
		at = b;
	}
	return at;
}

int word_on(const Para *q, int at)
{
	int kind = alnum(q->t, q->n, at);
	while (at < q->n && !isspace((unsigned char)q->t[at]) && alnum(q->t, q->n, at) == kind)
		at = on_char(q->t, q->n, at, 0);
	while (at < q->n && isspace((unsigned char)q->t[at]))
		at++;
	return at;
}

void word_at(const Para *q, int at, int *from, int *to)
{
	int a = at, b = at;
	if (a == q->n && a)
		a = b = on_char(q->t, q->n, a, 1);
	if (q->n) {
		int kind = alnum(q->t, q->n, a), sp = isspace((unsigned char)q->t[a]) != 0;
		while (a > 0) {
			int c = on_char(q->t, q->n, a, 1);
			if (alnum(q->t, q->n, c) != kind || (isspace((unsigned char)q->t[c]) != 0) != sp)
				break;
			a = c;
		}
		while (b < q->n && alnum(q->t, q->n, b) == kind && (isspace((unsigned char)q->t[b]) != 0) == sp)
			b = on_char(q->t, q->n, b, 0);
	}
	*from = a, *to = b;
}
