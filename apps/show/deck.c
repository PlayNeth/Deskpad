/* The slides (deck.h): made, copied, put in order, undone; and what designs and layouts give them. */
#include "../../common/i18n.h"
#include "deck.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *grown(void *p, size_t n)
{
	if (!(p = realloc(p, n ? n : 1)))
		abort();
	return p;
}

/* ---------- shapes ---------- */

Paint paint_solid(uint32_t c) { return (Paint){.kind = PAINT_SOLID, .c = c}; }

int paint_is(const Paint *a, const Paint *b)
{
	if (a->kind != b->kind || a->clear != b->clear)
		return 0;
	if (a->kind == PAINT_SOLID)
		return a->c == b->c;
	if (a->kind == PAINT_PIC)
		return a->pic == b->pic;
	if (a->kind == PAINT_NONE)
		return 1;
	if (a->nstop != b->nstop || a->angle != b->angle)
		return 0;
	for (int i = 0; i < a->nstop; i++)
		if (a->stop[i].c != b->stop[i].c || a->stop[i].at != b->stop[i].at)
			return 0;
	return 1;
}

Shape shape_new(int kind, double x, double y, double w, double h)
{
	Shape s;
	memset(&s, 0, sizeof s);
	s.kind = (uint8_t)kind, s.x = x, s.y = y, s.w = w, s.h = h, s.line = AUTO_COLOR, s.line_w = 1, s.wrap = 1;
	s.in[0] = s.in[2] = 7.2f, s.in[1] = s.in[3] = 3.6f;
	snprintf(s.geom, sizeof s.geom, "%s", kind == SH_LINE ? "line" : "rect");
	return s;
}

Shape shape_copy(const Shape *s)
{
	Shape n = *s;
	n.text = (Text){0};
	if (s->text.n) {
		n.text.p = grown(NULL, (size_t)(n.text.cap = s->text.n) * sizeof *n.text.p), n.text.n = s->text.n;
		for (int i = 0; i < s->text.n; i++)
			n.text.p[i] = para_copy(&s->text.p[i]);
	}
	if (s->npath)
		n.path = memcpy(grown(NULL, (size_t)s->npath * sizeof *n.path), s->path, (size_t)s->npath * sizeof *n.path);
	n.table = s->table ? table_copy(s->table) : NULL;
	if (n.chart)
		n.chart->ref++;
	if (s->alt)
		n.alt = strcpy(grown(NULL, strlen(s->alt) + 1), s->alt);
	return n;
}

ChartPart *chart_part(ChartDoc *c, const char *dir, const char *name, const char *type)
{
	c->part = grown(c->part, (size_t)(c->npart + 1) * sizeof *c->part);
	ChartPart *p = memset(&c->part[c->npart++], 0, sizeof *p);
	p->dir = strcpy(grown(NULL, strlen(dir) + 1), dir), p->name = strcpy(grown(NULL, strlen(name) + 1), name), p->type = strcpy(grown(NULL, strlen(type) + 1), type);
	return p;
}

void chart_drop(ChartDoc *c)
{
	if (!c || --c->ref > 0)
		return;
	for (int i = 0; i < c->npart; i++) {
		ChartPart *p = &c->part[i];
		for (int k = 0; k < p->nlink; k++)
			free(p->link[k].id), free(p->link[k].kind), free(p->link[k].to);
		free(p->dir), free(p->name), free(p->type), free(p->data), free(p->link);
	}
	plot_free(&c->plot), free(c->part), free(c);
}

void shape_free(Shape *s)
{
	text_clear(&s->text);
	free(s->path), table_free(s->table), free(s->alt), chart_drop(s->chart);
	s->path = NULL, s->alt = NULL, s->table = NULL, s->chart = NULL, s->npath = 0;
}

Shape *slide_add(Slide *s, Shape in)
{
	s->s = grown(s->s, (size_t)(s->n + 1) * sizeof *s->s);
	s->s[s->n] = in;
	return &s->s[s->n++];
}

void slide_cut(Slide *s, int i)
{
	shape_free(&s->s[i]);
	memmove(&s->s[i], &s->s[i + 1], (size_t)(--s->n - i) * sizeof *s->s);
}

void slide_raise(Slide *s, int from, int to)
{
	Shape t = s->s[from];
	if (to > from)
		memmove(&s->s[from], &s->s[from + 1], (size_t)(to - from) * sizeof t);
	else
		memmove(&s->s[to + 1], &s->s[to], (size_t)(from - to) * sizeof t);
	s->s[to] = t;
}

const char *shape_words(const Shape *s, char *out, size_t n)
{
	size_t k = 0;
	*out = 0;
	for (int i = 0; i < s->text.n; i++) {
		const Para *p = &s->text.p[i];
		if (k && p->n && k + 1 < n)
			out[k++] = ' ';
		for (int j = 0; j < p->n && k + 1 < n; j++)
			if (!strncmp(p->t + j, OBJECT, 3))
				j += 2;
			else
				out[k++] = (unsigned char)p->t[j] < 32 ? ' ' : p->t[j];
	}
	while (k && ((unsigned char)out[k - 1] & 0xc0) == 0x80 && k + 4 > n)   /* (not half a letter at its end) */
		k--;
	if (k && (unsigned char)out[k - 1] >= 0xc0)
		k--;
	out[k] = 0;
	return out;
}

int shape_blank(const Shape *s)
{
	for (int i = 0; i < s->text.n; i++)
		if (s->text.p[i].n)
			return 0;
	return 1;
}

/* ---------- slides ---------- */

int slide_id(void)
{
	static int last;
	return ++last;
}

Slide *slide_new(Deck *d)
{
	Slide *s = calloc(1, sizeof *s);
	if (!s)
		abort();
	s->ref = 1, s->serial = ++d->serial, s->id = slide_id(), s->layout = LAY_EMPTY, s->secs = 0.7f;
	Para *p = text_push(&s->notes);
	Look l = {.size = 24, .color = AUTO_COLOR, .back = AUTO_COLOR};
	Set st = {.line = 240, .fill = AUTO_COLOR, .rule = AUTO_COLOR};
	snprintf(l.font, sizeof l.font, "Liberation Sans");
	p->look = doc_look(d->pool, &l), p->set = doc_set(d->pool, &st);
	return s;
}

Slide *slide_copy(Deck *d, const Slide *o)
{
	Slide *s = grown(NULL, sizeof *s);
	*s = *o;
	s->ref = 1, s->serial = ++d->serial;
	s->s = grown(NULL, (size_t)o->n * sizeof *s->s);
	for (int i = 0; i < o->n; i++)
		s->s[i] = shape_copy(&o->s[i]);
	s->notes = (Text){0};
	for (int i = 0; i < o->notes.n; i++) {
		Para *p = text_push(&s->notes);
		para_free(p), *p = para_copy(&o->notes.p[i]);
	}
	return s;
}

const char *slide_title(const Slide *s, char *out, size_t n)
{
	*out = 0;
	for (int i = 0; i < s->n && !*out; i++)
		if (s->s[i].hold == HOLD_TITLE)
			shape_words(&s->s[i], out, n);
	return out;
}

const Jump jumps[JUMPS] = {{"#next", "nextslide", "next-page"}, {"#previous", "previousslide", "previous-page"}, {"#first", "firstslide", "first-page"}, {"#last", "lastslide", "last-page"}, {"#end", "endshow", "stop"}};

void link_to(const Slide *s, char *out, size_t n) { snprintf(out, n, "#slide-%d", s->id); }

int link_goes(const Deck *d, const char *to, int from)
{
	const int by[JUMPS] = {from + 1 < d->n ? from + 1 : -1, from - 1, 0, d->n - 1, d->n};
	for (int i = 0; i < JUMPS; i++)
		if (!strcmp(to, jumps[i].to))
			return by[i];
	int id = strncmp(to, "#slide-", 7) ? 0 : atoi(to + 7);
	for (int i = 0; i < d->n && id > 0; i++)
		if (d->slide[i]->id == id)
			return i;
	return -1;
}

void slide_drop(Slide *s)
{
	if (--s->ref)
		return;
	for (int i = 0; i < s->n; i++)
		shape_free(&s->s[i]);
	text_clear(&s->notes);
	free(s->s), free(s);
}

void deck_put(Deck *d, int i, Slide *s)
{
	d->slide = grown(d->slide, (size_t)(d->n + 1) * sizeof *d->slide);
	memmove(&d->slide[i + 1], &d->slide[i], (size_t)(d->n++ - i) * sizeof *d->slide);
	d->slide[i] = s;
	d->serial++;
}

void deck_take(Deck *d, int i)
{
	slide_drop(d->slide[i]);
	memmove(&d->slide[i], &d->slide[i + 1], (size_t)(--d->n - i) * sizeof *d->slide);
	d->serial++;
}

Slide *deck_own(Deck *d, int i)
{
	if (d->slide[i]->ref > 1) {
		Slide *s = slide_copy(d, d->slide[i]);
		slide_drop(d->slide[i]);
		d->slide[i] = s;
	}
	d->slide[i]->serial = ++d->serial;
	return d->slide[i];
}

int deck_design(Deck *d, const Design *g)
{
	d->design = grown(d->design, (size_t)(d->ndesign + 1) * sizeof *d->design);
	d->design[d->ndesign] = *g;
	return d->ndesign++;
}

/* ---------- another size; and from one presentation to another ---------- */

static Design design_copy(const Design *o)
{
	Design g = *o;
	g.s = grown(NULL, (size_t)g.n * sizeof *g.s);
	for (int k = 0; k < g.n; k++)
		g.s[k] = shape_copy(&o->s[k]);
	return g;
}

static void fit(Shape *s, double fx, double fy)   /* (its place by the new size; a picture and what's turned keep their proportions) */
{
	double k = s->kind == SH_PIC || s->turn != 0 ? fmin(fx, fy) : 0, cx = (s->x + s->w / 2) * fx, cy = (s->y + s->h / 2) * fy;
	s->w *= k ? k : fx, s->h *= k ? k : fy;
	s->x = cx - s->w / 2, s->y = cy - s->h / 2;
	if (s->table) {
		for (int c = 0; c < s->table->cols; c++)
			s->table->width[c] = (int32_t)(s->table->width[c] * fx);
		for (int r = 0; r < s->table->rows; r++)
			s->table->height[r] = (int32_t)(s->table->height[r] * fy);
	}
}

void deck_fit(Deck *d, double W, double H)
{
	double fx = W / d->w, fy = H / d->h;
	int *map = calloc((size_t)d->ndesign + 1, sizeof *map), had = d->ndesign;
	if (!map)
		abort();
	for (int i = 0; i < d->n; i++) {   /* (another of each design, for the new size: undone, the old ones are there still) */
		Slide *s = deck_own(d, i);
		int o = s->design;
		if (o < had && !map[o]) {
			Design g = design_copy(&d->design[o]);
			for (int k = 0; k < g.n; k++)
				fit(&g.s[k], fx, fy);
			for (int k = 0; k < 4; k++)
				g.at[k][0] *= fx, g.at[k][1] *= fy, g.at[k][2] *= fx, g.at[k][3] *= fy;
			map[o] = deck_design(d, &g);
		}
		s->design = map[o];
		for (int k = 0; k < s->n; k++)
			fit(&s->s[k], fx, fy);
	}
	free(map);
	d->w = W, d->h = H;
	for (int i = 0; i < d->n; i++)
		for (int k = 0; k < d->slide[i]->n; k++)
			shape_settle(d, &d->slide[i]->s[k]);
	d->serial++;
}

static int pic_brought(Deck *d, const Deck *o, int pic)
{
	if (!pic || d == o || pic > o->pool->npic)
		return d == o ? pic : 0;
	const Pic *p = &o->pool->pic[pic - 1];
	return doc_pic(d->pool, p->data, p->n, p->kind, p->w, p->h);
}

static uint16_t look_brought(Deck *d, const Deck *o, uint16_t look)
{
	Look l = o->pool->look[look];
	l.link = l.link ? doc_word(d->pool, o->pool->word[l.link]) : 0, l.pic = (uint16_t)pic_brought(d, o, l.pic);
	return doc_look(d->pool, &l);
}

static void text_brought(Deck *d, const Deck *o, Text *t)
{
	for (int i = 0; i < t->n; i++) {
		Para *p = &t->p[i];
		Set s = o->pool->set[p->set];
		s.list = s.list ? deck_list(d, &o->pool->list[s.list - 1]) : 0;
		p->set = doc_set(d->pool, &s), p->look = look_brought(d, o, p->look);
		for (int r = 0; r < p->nrun; r++)
			p->run[r].look = look_brought(d, o, p->run[r].look);
	}
}

Shape shape_brought(Deck *d, const Deck *o, const Shape *s)
{
	Shape n = shape_copy(s);
	if (d == o)
		return n;
	text_brought(d, o, &n.text);
	n.link = n.link ? doc_word(d->pool, o->pool->word[n.link]) : 0;
	n.pic = pic_brought(d, o, n.pic), n.fill.pic = pic_brought(d, o, n.fill.pic);
	return n;
}

static int design_is(const Design *a, const Design *b)
{
	return !strcmp(a->name, b->name) && !strcmp(a->head, b->head) && !strcmp(a->body, b->body) && a->n == b->n && !memcmp(a->color, b->color, sizeof a->color) && !memcmp(a->size, b->size, sizeof a->size) && a->back.kind == b->back.kind && (a->back.kind == PAINT_PIC || paint_is(&a->back, &b->back));
}

Slide *slide_brought(Deck *d, const Deck *o, const Slide *s)
{
	Slide *n = slide_copy(d, s);
	for (int i = 0; i < d->n; i++)
		if (d->slide[i]->id == s->id) {   /* (there already: this is another. One that was cut is still where links to it go, and so are those that come together) */
			n->id = slide_id();
			break;
		}
	if (d == o)
		return n;
	text_brought(d, o, &n->notes);
	for (int i = 0; i < n->n; i++)
		shape_free(&n->s[i]), n->s[i] = shape_brought(d, o, &s->s[i]);
	n->back.pic = pic_brought(d, o, n->back.pic);
	const Design *g = &o->design[s->design];
	int k = 0;
	while (k < d->ndesign && !design_is(&d->design[k], g))
		k++;
	if (k == d->ndesign) {
		Design c = design_copy(g);
		for (int i = 0; i < c.n; i++)
			shape_free(&c.s[i]), c.s[i] = shape_brought(d, o, &g->s[i]);
		c.back.pic = pic_brought(d, o, c.back.pic);
		k = deck_design(d, &c);
	}
	n->design = k;
	return n;
}

/* ---------- the deck, and undoing ---------- */

Deck *deck_new(void)
{
	Deck *d = calloc(1, sizeof *d);
	if (!d)
		abort();
	d->pool = doc_new();
	d->pool->adds = 1;   /* (PowerPoint adds the room after a paragraph to that before the next) */
	d->w = 960, d->h = 540;
	return d;
}

static State state_of(Deck *d, const char *what)
{
	State s = {.n = d->n, .at = d->at, .w = d->w, .h = d->h};
	snprintf(s.what, sizeof s.what, "%.60s", what);
	s.slide = grown(NULL, (size_t)d->n * sizeof *s.slide);
	for (int i = 0; i < d->n; i++)
		s.slide[i] = d->slide[i], d->slide[i]->ref++;
	return s;
}

static void state_free(State *s)
{
	for (int i = 0; i < s->n; i++)
		slide_drop(s->slide[i]);
	free(s->slide);
}

static void states_free(State **s, int *n)
{
	for (int i = 0; i < *n; i++)
		state_free(&(*s)[i]);
	free(*s);
	*s = NULL, *n = 0;
}

void deck_forget(Deck *d) { states_free(&d->undo, &d->nundo), states_free(&d->redo, &d->nredo), d->join = d->was = 0; }

void deck_free(Deck *d)
{
	if (!d)
		return;
	deck_forget(d);
	for (int i = 0; i < d->n; i++)
		slide_drop(d->slide[i]);
	for (int i = 0; i < d->ndesign; i++) {
		for (int k = 0; k < d->design[i].n; k++)
			shape_free(&d->design[i].s[k]);
		free(d->design[i].s);
	}
	pictures_forget();
	free(d->slide), free(d->design), doc_free(d->pool), free(d);
}

static int begun;

void deck_begin(Deck *d, const char *what)
{
	if (d->depth++)
		return;
	begun = d->serial;
	if (d->join && d->join == d->was && d->nundo) {   /* (goes on from the last: undone with it) */
		d->join = 0;
		return;
	}
	d->was = d->join, d->join = 0;
	if (d->nundo == 200) {
		state_free(&d->undo[0]);
		memmove(d->undo, d->undo + 1, (size_t)(--d->nundo) * sizeof *d->undo);
	}
	d->undo = grown(d->undo, (size_t)(d->nundo + 1) * sizeof *d->undo);
	d->undo[d->nundo++] = state_of(d, what);
}

void deck_end(Deck *d)
{
	if (--d->depth)
		return;
	if (d->serial != begun) {
		d->changed = 1;
		states_free(&d->redo, &d->nredo);
		return;
	}
	const State *s = &d->undo[d->nundo - 1];   /* (nothing came of it) */
	int same = d->nundo && s->n == d->n && s->w == d->w && s->h == d->h;
	for (int i = 0; i < d->n && same; i++)
		same = s->slide[i] == d->slide[i];
	if (same)
		state_free(&d->undo[--d->nundo]);
}

void deck_join(Deck *d, int key) { d->join = key; }

int deck_undo(Deck *d, int redo)
{
	State **from = redo ? &d->redo : &d->undo, **to = redo ? &d->undo : &d->redo;
	int *nf = redo ? &d->nredo : &d->nundo, *nt = redo ? &d->nundo : &d->nredo;
	if (!*nf)
		return 0;
	State s = (*from)[--*nf];
	*to = grown(*to, (size_t)(*nt + 1) * sizeof **to);
	(*to)[(*nt)++] = state_of(d, s.what);
	for (int i = 0; i < d->n; i++)
		slide_drop(d->slide[i]);
	free(d->slide);
	d->slide = s.slide, d->n = s.n, d->at = s.at, d->w = s.w, d->h = s.h;
	d->serial++, d->changed = 1, d->join = d->was = 0;
	return 1;
}

/* ---------- designs ---------- */

typedef struct { const char *name, *head, *body; uint32_t c[C_COLORS]; uint32_t title, words; int deco; } Usual;
static const Usual usual[] = {
	{N_("Plain"), "Liberation Sans", "Liberation Sans", {0x000000, 0xffffff, 0x1f3864, 0xe7e6e6, 0x0a246a, 0xc0392b, 0x2e8b57, 0xf0b41c, 0x6a4c93, 0x1f7a8c, 0x0563c1, 0x954f72}, 0x000000, 0x202020, 0},
	{N_("Blue Bar"), "Liberation Sans", "Liberation Sans", {0x1a1a1a, 0xffffff, 0x0a246a, 0xdfe7f5, 0x0a246a, 0x3a6ea5, 0xa6caf0, 0xf0b41c, 0xc0392b, 0x2e8b57, 0x0563c1, 0x954f72}, 0xffffff, 0x1a1a1a, 1},
	{N_("Night"), "Liberation Sans", "Liberation Sans", {0xffffff, 0x0b1430, 0xf7d774, 0x1b2c5e, 0xf7d774, 0x6fa8ff, 0x7ddba3, 0xff8f6b, 0xc9a0ff, 0x62d2e0, 0x9cc8ff, 0xc9a0ff}, 0xf7d774, 0xffffff, 2},
	{N_("Paper"), "Liberation Serif", "Liberation Serif", {0x3b2f23, 0xfbf6ea, 0x7a1f1f, 0xefe3c8, 0x7a1f1f, 0x8a6d3b, 0x4f6d4a, 0x2f5d7c, 0xb8562e, 0x6b4a6e, 0x2f5d7c, 0x6b4a6e}, 0x7a1f1f, 0x3b2f23, 3},
	{N_("Green Edge"), "Liberation Sans", "Liberation Sans", {0x1d2b22, 0xffffff, 0x1c6b3c, 0xe3f2e7, 0x1c8a42, 0x7cc043, 0x147a7a, 0xf0b41c, 0xd9572b, 0x4a6fa5, 0x147a7a, 0x4a6fa5}, 0x1c6b3c, 0x1d2b22, 4},
	{N_("Slate"), "Liberation Sans", "Liberation Sans", {0xf4f6f8, 0x2b3440, 0xffffff, 0x3c4958, 0xff7a45, 0x4fc3d9, 0xffc857, 0x8bd17c, 0xe58fb1, 0xa3b1c2, 0x7fd0ff, 0xe58fb1}, 0xffffff, 0xe6ebf0, 5},
	{N_("Teal Desktop"), "Liberation Sans", "Liberation Sans", {0xffffff, 0x006d6d, 0xffffff, 0x005454, 0xffd84a, 0xffffff, 0x0a246a, 0xff9b71, 0xa6e3d7, 0xc0c0c0, 0xc4f0ff, 0xe6d0ff}, 0xffffff, 0xffffff, 6},
	{N_("Sunrise"), "Liberation Sans", "Liberation Sans", {0x3a1f2b, 0xfff8f2, 0xb3331f, 0xffe1c9, 0xd9572b, 0xf0a030, 0x9c2f5e, 0x5b6abf, 0x3b8f7a, 0x7a5c48, 0x9c2f5e, 0x5b6abf}, 0xb3331f, 0x3a1f2b, 7},
};
int deck_ndesigns(void) { return (int)(sizeof usual / sizeof *usual); }
const char *design_name(int i) { return usual[i].name; }

static void deco(Design *g, double x, double y, double w, double h, Paint f)
{
	g->s = grown(g->s, (size_t)(g->n + 1) * sizeof *g->s);
	g->s[g->n] = shape_new(SH_SHAPE, x, y, w, h);
	g->s[g->n++].fill = f;
}

static Paint shade(uint32_t a, uint32_t b, int angle)
{
	Paint p = {.kind = PAINT_SHADE, .nstop = 2, .angle = (int16_t)angle, .c = a};
	p.stop[0].c = a, p.stop[1].c = b, p.stop[1].at = 100;
	return p;
}

int deck_usual(Deck *d, int k)
{
	const Usual *u = &usual[k];
	Design g;
	double W = d->w, H = d->h, m = W * 0.06;
	for (int i = 0; i < d->ndesign; i++)
		if (!strcmp(d->design[i].name, u->name) && !strcmp(d->design[i].head, u->head) && !memcmp(d->design[i].color, u->c, sizeof u->c) && fabs(d->design[i].at[3][0] + d->design[i].at[3][2] + m - W) < 1)
			return i;
	memset(&g, 0, sizeof g);
	snprintf(g.name, sizeof g.name, "%s", u->name), snprintf(g.head, sizeof g.head, "%s", u->head), snprintf(g.body, sizeof g.body, "%s", u->body);
	memcpy(g.color, u->c, sizeof g.color);
	g.title = u->title, g.words = u->words, g.back = paint_solid(u->c[C_LIGHT1]);
	g.align = A_CENTER, g.title_align = A_START;
	g.size[0] = 88, g.size[1] = 72, g.size[2] = 56;
	const double at[4][4] = {{m * 1.5, H * 0.24, W - 3 * m, H * 0.26}, {m * 1.5, H * 0.53, W - 3 * m, H * 0.2}, {m, H * 0.055, W - 2 * m, H * 0.16}, {m, H * 0.25, W - 2 * m, H * 0.62}};
	memcpy(g.at, at, sizeof at);
	switch (u->deco) {
	case 0: g.title_align = A_CENTER; break;
	case 1:
		deco(&g, 0, 0, W, H * 0.2, shade(0x0a246a, 0x3a6ea5, 0)), deco(&g, 0, H * 0.2, W, 4, paint_solid(0xf0b41c));
		g.at[2][1] = H * 0.03, g.at[2][3] = H * 0.14, g.size[1] = 68, g.bold = 1;
		break;
	case 2: g.back = shade(0x0b1430, 0x24408e, 90), deco(&g, m, H * 0.215, W - 2 * m, 2, paint_solid(0xf7d774)); break;
	case 3: deco(&g, 0, 0, W * 0.022, H, paint_solid(0x7a1f1f)), deco(&g, W * 0.03, 0, 2, H, paint_solid(0x8a6d3b)); break;
	case 4: deco(&g, 0, 0, W, H * 0.028, shade(0x1c8a42, 0x7cc043, 0)), deco(&g, 0, H * 0.972, W, H * 0.028, shade(0x7cc043, 0x1c8a42, 0)); break;
	case 5: deco(&g, m, H * 0.215, W * 0.1, 5, paint_solid(0xff7a45)); break;
	case 6: g.back = shade(0x008080, 0x005454, 90), deco(&g, 0, H * 0.94, W, H * 0.06, paint_solid(0xc0c0c0)); break;
	default: g.back = shade(0xfff8f2, 0xffe1c9, 90), deco(&g, 0, H * 0.965, W, H * 0.035, shade(0xf0a030, 0x9c2f5e, 0)); break;
	}
	return deck_design(d, &g);
}

/* ---------- text as it begins ---------- */

const int level_part[9] = {100, 86, 72, 64, 64, 64, 64, 64, 64};

uint16_t deck_list(Deck *d, const List *l)
{
	for (int i = 0; i < d->pool->nlist; i++)
		if (!memcmp(&d->pool->list[i], l, sizeof *l))
			return (uint16_t)(i + 1);
	return (uint16_t)doc_list(d->pool, l);
}

void level_set(Deck *d, Set *s, int level, int kind)
{
	static const char *const dot[] = {"\xe2\x80\xa2", "\xe2\x80\x93", "\xe2\x80\xa2", "\xe2\x80\x93", "\xc2\xbb"};
	level = level < 0 ? 0 : level > 8 ? 8 : level;
	s->level = (uint8_t)level;
	if (kind < 0) {
		s->list = 0, s->left = level * 540, s->first = 0;
		return;
	}
	List l;
	list_usual(&l, kind);
	for (int i = 0; i < 9; i++) {
		l.lv[i].left = 450 + i * 540, l.lv[i].hang = 450;
		if (kind == N_BULLET)
			snprintf(l.lv[i].text, sizeof l.lv[i].text, "%s", dot[i > 4 ? 4 : i]);
	}
	s->list = deck_list(d, &l);
	s->left = 450 + level * 540, s->first = -450;
}

uint16_t plain_look(Deck *d, const Design *g, int size)
{
	Look l = {.size = (uint16_t)size, .color = g ? g->words : 0, .back = AUTO_COLOR};
	snprintf(l.font, sizeof l.font, "%s", g ? g->body : "Liberation Sans");
	return doc_look(d->pool, &l);
}

Para hold_para(Deck *d, const Design *g, int hold, int first)
{
	Para p = {0};
	Look l = {.size = 36, .color = g->words, .back = AUTO_COLOR};
	Set s = {.line = 240, .fill = AUTO_COLOR, .rule = AUTO_COLOR};
	snprintf(l.font, sizeof l.font, "%s", hold == HOLD_TITLE ? g->head : g->body);
	if (hold == HOLD_TITLE)
		l.size = (uint16_t)g->size[first ? 0 : 1], l.color = first && g->title == g->color[C_LIGHT1] && g->back.kind == PAINT_SOLID && g->back.c == g->title ? g->color[C_DARK2] : g->title, l.flags = g->bold ? L_BOLD : 0, s.align = first ? g->align : g->title_align, s.line = 216;
	else if (hold == HOLD_SUBTITLE)
		l.size = (uint16_t)(g->size[2] * 6 / 7), s.align = g->align;
	else if (hold == HOLD_BODY)
		l.size = (uint16_t)g->size[2], s.before = 200, s.line = 216, level_set(d, &s, 0, N_BULLET);
	else if (hold)
		l.size = 24, s.align = hold == HOLD_DATE ? A_START : hold == HOLD_FOOTER ? A_CENTER : A_END;
	p.look = doc_look(d->pool, &l), p.set = doc_set(d->pool, &s);
	return para_copy(&p);
}

static Shape hold_shape(Deck *d, const Design *g, int hold, int first, const double *r)
{
	Shape s = shape_new(SH_SHAPE, r[0], r[1], r[2], r[3]);
	s.hold = (uint8_t)hold, s.fit = FIT_SHRINK;
	s.valign = hold == HOLD_TITLE ? first ? 2 : 1 : 0;
	Para *p = text_push(&s.text);
	para_free(p), *p = hold_para(d, g, hold, first);
	return s;
}

void slide_lay(Deck *d, Slide *s, int layout)
{
	const Design *g = &d->design[s->design];
	double two[2][4], gap = d->w * 0.02;
	memcpy(two[0], g->at[3], sizeof two[0]), memcpy(two[1], g->at[3], sizeof two[1]);
	two[0][2] = two[1][2] = (g->at[3][2] - gap) / 2, two[1][0] = g->at[3][0] + two[0][2] + gap;
	struct { int hold; const double *r; } want[3] = {{HOLD_TITLE, layout == LAY_TITLE ? g->at[0] : g->at[2]}, {layout == LAY_TITLE ? HOLD_SUBTITLE : HOLD_BODY, layout == LAY_TITLE ? g->at[1] : layout == LAY_TWO ? two[0] : g->at[3]}, {HOLD_BODY, two[1]}};
	int n = layout == LAY_EMPTY ? 0 : layout == LAY_HEAD ? 1 : layout == LAY_TWO ? 3 : 2, first = layout == LAY_TITLE, at = 0;
	char *done = calloc((size_t)s->n + 4, 1);
	if (!done)
		abort();
	for (int k = 0; k < n; k++) {
		int i = 0, title = want[k].hold == HOLD_TITLE;
		while (i < s->n && (done[i] || !s->s[i].hold || s->s[i].hold > HOLD_BODY || (s->s[i].hold == HOLD_TITLE) != title))
			i++;
		if (i == s->n) {   /* (none for it: a new one, after the last that was) */
			slide_add(s, hold_shape(d, g, want[k].hold, first, want[k].r));
			memmove(done + at + 1, done + at, (size_t)(s->n - 1 - at));
			slide_raise(s, s->n - 1, at), i = at;
		} else {
			Shape *o = &s->s[i];
			int turned = o->hold != want[k].hold || (title && first != (s->layout == LAY_TITLE));
			o->x = want[k].r[0], o->y = want[k].r[1], o->w = want[k].r[2], o->h = want[k].r[3], o->turn = 0;
			if (turned) {   /* (a subtitle becomes a list, and the other way) */
				o->hold = (uint8_t)want[k].hold, o->valign = title ? first ? 2 : 1 : 0;
				Para q = hold_para(d, g, want[k].hold, first);
				for (int j = 0; j < o->text.n; j++) {
					Para *p = &o->text.p[j];
					uint16_t size = d->pool->look[q.look].size;
					p->set = q.set;
					for (int r = 0; r < p->nrun; r++) {
						Look l = d->pool->look[p->run[r].look];
						l.size = size;
						p->run[r].look = doc_look(d->pool, &l);
					}
					p->look = q.look;
					free(p->laid), p->laid = NULL;
				}
				para_free(&q);
			}
		}
		done[i] = 1, at = i + 1;
	}
	for (int i = s->n - 1; i >= 0; i--)   /* (what this one hasn't, when there's nothing in it) */
		if (!done[i] && s->s[i].hold && s->s[i].hold <= HOLD_BODY) {
			if (shape_blank(&s->s[i]))
				slide_cut(s, i), memmove(done + i, done + i + 1, (size_t)(s->n - i));
		}
	free(done);
	s->layout = layout;
}

/* a colour of one design's, as the other has it */
static uint32_t recolor(const Design *a, const Design *b, uint32_t c, int words)
{
	if (c == AUTO_COLOR)
		return c;
	if (words == 2 && c == a->title)
		return b->title;
	if (words && c == a->words)
		return b->words;
	if (words && c == a->title)
		return b->title;
	for (int i = 0; i < C_COLORS; i++)
		if (a->color[i] == c)
			return b->color[i];
	return c;
}

static void repaint(const Design *a, const Design *b, Paint *p)
{
	p->c = recolor(a, b, p->c, 0);
	for (int i = 0; i < p->nstop; i++)
		p->stop[i].c = recolor(a, b, p->stop[i].c, 0);
}

void slide_design(Deck *d, Slide *s, int design)
{
	const Design *a = &d->design[s->design], *b = &d->design[design];
	if (s->design == design)
		return;
	for (int i = 0; i < s->n; i++) {
		Shape *o = &s->s[i];
		int title = o->hold == HOLD_TITLE, first = s->layout == LAY_TITLE;
		repaint(a, b, &o->fill), o->line = recolor(a, b, o->line, 0);
		if (o->table) {
			o->table->color = recolor(a, b, o->table->color, 0);
			for (int k = 0; k < o->table->rows * o->table->cols; k++)
				o->table->cell[k].fill = recolor(a, b, o->table->cell[k].fill, 0);
		}
		Para q = hold_para(d, b, o->hold ? o->hold : HOLD_NONE, first), was = hold_para(d, a, o->hold ? o->hold : HOLD_NONE, first);
		const Look nl = d->pool->look[q.look], wl = d->pool->look[was.look];
		uint8_t al = d->pool->set[q.set].align, wal = d->pool->set[was.set].align;
		para_free(&q), para_free(&was);
		for (int k = 0; k < o->text.n; k++) {
			Para *p = &o->text.p[k];
			for (int r = -1; r < p->nrun; r++) {
				uint16_t *at = r < 0 ? &p->look : &p->run[r].look;
				Look l = d->pool->look[*at];
				if (!strcmp(l.font, a->head) && title)
					memcpy(l.font, nl.font, sizeof l.font);
				else if (!strcmp(l.font, a->body))
					snprintf(l.font, sizeof l.font, "%s", b->body);
				l.color = o->hold && l.color == wl.color ? nl.color : recolor(a, b, l.color, title ? 2 : 1);
				if (o->hold && l.size == wl.size)
					l.size = nl.size;
				if (title && (l.flags & L_BOLD) == (wl.flags & L_BOLD))
					l.flags = (uint16_t)((l.flags & ~L_BOLD) | (nl.flags & L_BOLD));
				*at = doc_look(d->pool, &l);
			}
			Set st = d->pool->set[p->set];
			if (o->hold && st.align == wal)
				st.align = al, p->set = doc_set(d->pool, &st);
			free(p->laid), p->laid = NULL;
		}
	}
	/* those still where the old one had them go where the new one has them */
	const double *had[4] = {a->at[0], a->at[1], a->at[2], a->at[3]};
	for (int i = 0; i < s->n; i++) {
		Shape *o = &s->s[i];
		for (int k = 0; o->hold && k < 4; k++)
			if (fabs(o->x - had[k][0]) < 1 && fabs(o->y - had[k][1]) < 1 && fabs(o->w - had[k][2]) < 1 && fabs(o->h - had[k][3]) < 1) {
				o->x = b->at[k][0], o->y = b->at[k][1], o->w = b->at[k][2], o->h = b->at[k][3];
				break;
			}
	}
	s->design = design, s->back = (Paint){0};
}
