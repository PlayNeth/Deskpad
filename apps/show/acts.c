/* What the menus and the buttons do: to letters and paragraphs, to shapes, to tables, to slides; and finding. */
#include "../../common/clip.h"
#include "../../common/i18n.h"
#include "show.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>

/* ---------- letters and paragraphs: those chosen, or all of the shapes that are ---------- */

const Look *look_now(void)
{
	if (in_text != IN_NONE) {
		uint16_t k = pen();   /* (first: it may put one there) */
		return &deck->pool->look[k];
	}
	for (int i = 0; i < nsel; i++) {
		const Shape *s = shape_at(sel[i]);
		if (s->text.n)
			return &deck->pool->look[s->text.p[0].nrun ? s->text.p[0].run[0].look : s->text.p[0].look];
	}
	return NULL;
}

const Set *set_now(void)
{
	if (in_text != IN_NONE)
		return &deck->pool->set[words()->p[caret.p].set];
	for (int i = 0; i < nsel; i++)
		if (shape_at(sel[i])->text.n)
			return &deck->pool->set[shape_at(sel[i])->text.p[0].set];
	return NULL;
}

static const uint16_t sizes[] = {8, 9, 10, 11, 12, 14, 16, 18, 20, 24, 28, 32, 36, 40, 44, 48, 54, 60, 66, 72, 80, 88, 96, 115, 138, 166, 200};

static void looked(Look *l, const Change *c)
{
	int n = (int)(sizeof sizes / sizeof *sizes), i = 0;
	l->flags = (uint16_t)((l->flags & ~c->clear) | c->set);
	if (c->set & L_SUP) l->flags &= (uint16_t)~L_SUB;
	if (c->set & L_SUB) l->flags &= (uint16_t)~L_SUP;
	if (c->what & CH_FONT) look_font(l, c->l.font);
	if (c->what & CH_SIZE) l->size = c->l.size;
	if (c->what & CH_COLOR) l->color = c->l.color;
	if (c->what & CH_LINK) l->link = c->l.link, l->color = c->l.color == AUTO_COLOR ? l->color : c->l.color;
	if (c->what & CH_GROW) {
		while (i < n - 1 && sizes[i] * 2 <= l->size)
			i++;
		l->size = (uint16_t)(sizes[i] * 2);
	}
	if (c->what & CH_SHRINK) {
		i = n - 1;
		while (i > 0 && sizes[i] * 2 >= l->size)
			i--;
		l->size = (uint16_t)(sizes[i] * 2);
	}
}

static void para_looked(Para *p, int f, int e, const Change *c)
{
	for (int at = f; at < e;) {
		int r = 0;
		while (p->run[r].end <= at)
			r++;
		int z = p->run[r].end < e ? p->run[r].end : e;
		Look l = deck->pool->look[p->run[r].look];
		looked(&l, c);
		para_look(p, at, z, doc_look(deck->pool, &l)), at = z;
	}
	if (e == p->n) {
		Look l = deck->pool->look[p->look];
		looked(&l, c);
		l.link = 0, p->look = doc_look(deck->pool, &l);
		free(p->laid), p->laid = NULL;
	}
}

void change_look(Change c, const char *what)
{
	if (in_text != IN_NONE && !marked()) {
		const Para *p = &words()->p[caret.p];
		int inside = caret.at > 0 && caret.at < p->n && !strchr(" \t\n", p->t[caret.at]) && !strchr(" \t\n", p->t[caret.at - 1]);
		if (inside) {   /* (the word it's in the middle of) */
			Pos ca = caret, an = anchor;
			words_choose(caret, 0);
			if (pos_cmp(first(), ca) < 0 && pos_cmp(last(), ca) > 0)
				change_look(c, what);
			caret = ca, anchor = an;
			refresh();
			return;
		}
		Look l = *look_now();
		looked(&l, &c);
		pen_set(doc_look(deck->pool, &l));
		if (!p->n) {
			uint16_t k = pen();
			deck_begin(deck, what);
			Para *q = &words_own()->p[caret.p];
			q->look = k, free(q->laid), q->laid = NULL;
			deck_end(deck);
			words_changed();
			pen_set(k);
		}
		refresh();
		return;
	}
	if (in_text == IN_NONE && !nsel)
		return;
	deck_begin(deck, what);
	if (in_text != IN_NONE) {
		Pos a = first(), b = last();
		Text *t = words_own();
		for (int i = a.p; i <= b.p; i++)
			para_looked(&t->p[i], i == a.p ? a.at : 0, i == b.p ? b.at : t->p[i].n, &c);
		pen_set(0xffff);
	} else {
		Slide *s = own();
		for (int i = 0; i < nsel; i++) {
			Text *t = &s->s[sel[i]].text;
			for (int k = 0; k < t->n; k++)
				para_looked(&t->p[k], 0, t->p[k].n, &c);
			shape_settle(deck, &s->s[sel[i]]);
		}
	}
	deck_end(deck);
	if (in_text != IN_NONE)
		words_changed();
	refresh();
}

static int all_have(unsigned flag)
{
	if (in_text != IN_NONE && marked()) {
		Pos a = first(), b = last();
		const Text *t = words();
		for (int i = a.p; i <= b.p; i++)
			for (int r = 0, from = 0; r < t->p[i].nrun; from = t->p[i].run[r++].end)
				if (t->p[i].run[r].end > (i == a.p ? a.at : 0) && from < (i == b.p ? b.at : t->p[i].n) && !(deck->pool->look[t->p[i].run[r].look].flags & flag))
					return 0;
		return 1;
	}
	const Look *l = look_now();
	return l && l->flags & flag;
}

void toggle(unsigned flag, const char *what)
{
	int on = all_have(flag);
	change_look((Change){.set = on ? 0 : flag, .clear = on ? flag : 0}, what);
}

void change_set(SetChange f, const void *arg, const char *what)
{
	if (in_text == IN_NONE && !nsel)
		return;
	deck_begin(deck, what);
	Slide *o = own();
	for (int i = 0; i < (in_text == IN_NONE ? nsel : 1); i++) {
		Text *t = in_text == IN_NOTES ? &o->notes : in_text >= 0 ? &o->s[in_text].text : &o->s[sel[i]].text;
		int a = in_text == IN_NONE ? 0 : first().p, b = in_text == IN_NONE ? t->n - 1 : last().p;
		for (int k = a; k <= b; k++) {
			Set s = deck->pool->set[t->p[k].set];
			f(&s, arg);
			t->p[k].set = doc_set(deck->pool, &s);
			free(t->p[k].laid), t->p[k].laid = NULL;
		}
		if (in_text == IN_NONE)
			shape_settle(deck, &o->s[sel[i]]);
	}
	deck_end(deck);
	if (in_text != IN_NONE)
		words_changed();
	refresh();
}

static void aligned(Set *s, const void *arg) { s->align = *(const uint8_t *)arg; }
void align(int a) { uint8_t v = (uint8_t)a; change_set(aligned, &v, _("Alignment")); }

static void indented(Set *s, const void *arg)
{
	int by = *(const int *)arg, lv = s->level + by;
	if (lv < 0 || lv > 8)
		return;
	int kind = s->list ? deck->pool->list[s->list - 1].lv[0].kind : -1;
	if (kind == N_BULLET || kind < 0) {   /* (a list of its own keeps its marks: only how deep) */
		int32_t left = s->left, f = s->first;
		uint16_t l = s->list;
		if (l)
			s->level = (uint8_t)lv, s->left = left + by * 540, s->first = f;
		else
			level_set(deck, s, lv, -1);
		s->left = s->left < 0 ? 0 : s->left;
	} else
		level_set(deck, s, lv, kind);
}
void indent(int by)
{
	const int *part = level_part;   /* (in a layout's own text, deeper is smaller too) */
	int own_text = in_text >= 0 && shape_at(in_text)->hold == HOLD_BODY, a = first().p, b = last().p;
	deck_begin(deck, _("Indent"));
	for (int i = a; own_text && i <= b; i++) {
		const Set *s = &deck->pool->set[words()->p[i].set];
		int lv = s->level + by;
		if (lv < 0 || lv > 8 || part[lv] == part[s->level])
			continue;
		double k = (double)part[lv] / part[s->level];
		Para *p = &words_own()->p[i];
		for (int r = -1; r < p->nrun; r++) {
			uint16_t *w = r < 0 ? &p->look : &p->run[r].look;
			Look l = deck->pool->look[*w];
			l.size = (uint16_t)fmin(fmax(lround(l.size * k), 8), 1600), *w = doc_look(deck->pool, &l);
		}
	}
	pen_set(0xffff);
	change_set(indented, &by, _("Indent"));
	deck_end(deck);
}

static void listed(Set *s, const void *arg)
{
	int kind = *(const int *)arg;
	level_set(deck, s, kind < 0 ? 0 : s->level, kind);
}
void list_toggle(int kind)
{
	if (in_text == IN_NOTES)   /* (they've no lists) */
		return;
	const Set *s = set_now();
	int now = s && s->list ? deck->pool->list[s->list - 1].lv[0].kind : -1;
	kind = kind == now ? -1 : kind;
	change_set(listed, &kind, _("List"));
}

/* ---------- shapes ---------- */

void change_shapes(ShapeChange f, const void *arg, const char *what)
{
	if (!nsel)
		return;
	deck_begin(deck, what);
	Slide *s = own();
	for (int i = 0; i < nsel; i++)
		f(&s->s[sel[i]], arg), shape_settle(deck, &s->s[sel[i]]);
	deck_end(deck);
	refresh();
}

static void filled(Shape *s, const void *p)
{
	if (s->kind == SH_SHAPE)
		s->fill = *(const Paint *)p;
}
void fill_with(Paint p)
{
	int r, c;
	if (table_now(&r, &c) >= 0)
		table_fill(p.kind == PAINT_SOLID ? p.c : AUTO_COLOR);
	else
		change_shapes(filled, &p, _("Fill Color"));
}

static void lined(Shape *s, const void *p)
{
	if (s->table)
		s->table->color = *(const uint32_t *)p == AUTO_COLOR ? 0 : *(const uint32_t *)p, s->table->line = *(const uint32_t *)p == AUTO_COLOR ? 0 : s->table->line ? s->table->line : 8;
	else if (s->kind != SH_CHART && (s->kind != SH_LINE || *(const uint32_t *)p != AUTO_COLOR))
		s->line = *(const uint32_t *)p;
}
void line_with(uint32_t c) { change_shapes(lined, &c, _("Line Color")); }

static int by_place(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

void delete_picked(void)
{
	if (in_text != IN_NONE) {
		words_cut(_("Delete"));
		return;
	}
	if (!nsel)
		return;
	deck_begin(deck, _("Delete"));
	Slide *s = own();
	qsort(sel, (size_t)nsel, sizeof *sel, by_place);
	for (int i = nsel - 1; i >= 0; i--)
		slide_cut(s, sel[i]);
	deck_end(deck);
	nsel = 0;
	refresh();
}

static void put_copies(const Shape *from, int n, double by, const char *what)
{
	deck_begin(deck, what);
	Slide *s = own();
	nsel = 0;
	for (int i = 0; i < n; i++) {
		Shape c = shape_copy(&from[i]);
		c.x += by, c.y += by;
		slide_add(s, c);
		if (nsel < MAX_SEL)
			sel[nsel++] = s->n - 1;
	}
	deck_end(deck);
	refresh();
}

void duplicate_picked(void)
{
	if (!nsel)
		return;
	leave_text();
	qsort(sel, (size_t)nsel, sizeof *sel, by_place);
	int n = nsel;
	Shape *t = calloc((size_t)n + 1, sizeof *t);
	if (!t)
		abort();
	for (int i = 0; i < n; i++)
		t[i] = *shape_at(sel[i]);
	put_copies(t, n, 12, _("Duplicate"));
	free(t);
}

void pick_all(void)
{
	if (in_text != IN_NONE) {
		const Text *t = words();
		anchor = (Pos){0, 0}, caret = (Pos){t->n - 1, t->p[t->n - 1].n}, at_end = 0, pen_set(0xffff);
	} else
		for (nsel = 0; nsel < slide()->n && nsel < MAX_SEL; nsel++)
			sel[nsel] = nsel;
	refresh();
}

void order(int how)
{
	if (!nsel)
		return;
	deck_begin(deck, _("Order"));
	Slide *s = own();
	int n = nsel;
	qsort(sel, (size_t)n, sizeof *sel, by_place);
	if (how > 0)
		for (int i = n - 1; i >= 0; i--) {
			int top = i == n - 1 ? s->n - 1 : sel[i + 1] - 1, to = how == 2 ? top : sel[i] + 1 > top ? top : sel[i] + 1;
			slide_raise(s, sel[i], to), sel[i] = to;
		}
	else
		for (int i = 0; i < n; i++) {
			int low = i ? sel[i - 1] + 1 : 0, to = how == -2 ? low : sel[i] - 1 < low ? low : sel[i] - 1;
			slide_raise(s, sel[i], to), sel[i] = to;
		}
	if (in_text >= 0 && n == 1)
		in_text = sel[0];
	deck_end(deck);
	refresh();
}

void nudge(double dx, double dy)
{
	unsigned key = (unsigned)deck->at;   /* (the same ones, moved on: one step) */
	for (int i = 0; i < nsel; i++)
		key = key * 31 + (unsigned)sel[i] + 1;
	deck_join(deck, (int)(key & 0x3fffffff) | 0x40000000);
	deck_begin(deck, _("Move"));
	Slide *s = own();
	for (int i = 0; i < nsel; i++)
		s->s[sel[i]].x += dx, s->s[sel[i]].y += dy;
	deck_end(deck);
	refresh();
}

static int across_;
static int by_middle(const void *a, const void *b)
{
	const Shape *x = shape_at(*(const int *)a), *y = shape_at(*(const int *)b);
	double d = across_ ? x->x + x->w / 2 - y->x - y->w / 2 : x->y + x->h / 2 - y->y - y->h / 2;
	return d < 0 ? -1 : d > 0;
}

void line_up(int how)
{
	double x = 0, y = 0, w = deck->w, h = deck->h;
	if (!nsel || (how > 5 && nsel < 3))
		return;
	if (nsel > 1)   /* (one alone: on the slide) */
		picked_box(&x, &y, &w, &h);
	deck_begin(deck, _("Align"));
	Slide *s = own();
	if (how > 5) {   /* (as much room between each and the next) */
		int order_[MAX_SEL];
		double sum = 0, at;
		memcpy(order_, sel, (size_t)nsel * sizeof *sel);
		across_ = how == 6;
		qsort(order_, (size_t)nsel, sizeof *order_, by_middle);
		for (int i = 0; i < nsel; i++)
			sum += across_ ? s->s[order_[i]].w : s->s[order_[i]].h;
		at = across_ ? x : y;
		double gap = ((across_ ? w : h) - sum) / (nsel - 1);
		for (int i = 0; i < nsel; i++) {
			Shape *o = &s->s[order_[i]];
			*(across_ ? &o->x : &o->y) = at, at += (across_ ? o->w : o->h) + gap;
		}
	} else
		for (int i = 0; i < nsel; i++) {
			Shape *o = &s->s[sel[i]];
			if (how < 3)
				o->x = x + (w - o->w) * how / 2;
			else
				o->y = y + (h - o->h) * (how - 3) / 2;
		}
	deck_end(deck);
	refresh();
}

/* ---------- put in ---------- */

void picture_put(const void *data, size_t n)
{
	const char *kind;
	int w, h;
	if (!pic_kind(data, n, &kind, &w, &h)) {
		ui_message(_("Deskpad Show"), _("That isn't a picture that can be put in a document. PNG, JPEG, GIF and BMP are."));
		return;
	}
	leave_text();
	int p = doc_pic(deck->pool, data, n, kind, w, h);
	double k = fmin(1, fmin(deck->w * 0.7 / (w * 0.75), deck->h * 0.7 / (h * 0.75)));
	Shape s = shape_new(SH_PIC, 0, 0, w * 0.75 * k, h * 0.75 * k);
	s.pic = p, s.x = (deck->w - s.w) / 2, s.y = (deck->h - s.h) / 2;
	deck_begin(deck, _("Picture"));
	Slide *o = own();
	for (int i = 0; i < o->n; i++)   /* (in the place of an empty one for text, when there's one) */
		if (o->s[i].hold == HOLD_BODY && shape_blank(&o->s[i])) {
			const Shape *b = &o->s[i];
			k = fmin(b->w / s.w, b->h / s.h), s.w *= k, s.h *= k, s.x = b->x + (b->w - s.w) / 2, s.y = b->y + (b->h - s.h) / 2;
			slide_cut(o, i);
			break;
		}
	slide_add(o, s);
	picked_only(o->n - 1);
	deck_end(deck);
	refresh();
}

char *file_whole(const char *p, size_t *size)
{
	FILE *f = p && *p ? fopen(p, "re") : NULL;
	Buf b = {0};
	char t[16384];
	size_t n;
	while (f && (n = fread(t, 1, sizeof t, f)) > 0 && b.n < (200u << 20))
		buf_add(&b, t, n);
	if (f)
		fclose(f);
	*size = b.n;
	return b.p;
}

void picture_file(const char *p)
{
	size_t n;
	char *d = file_whole(p, &n);
	picture_put(d ? d : "", n);
	free(d);
}

void field_put(int kind)
{
	if (in_text == IN_NONE && nsel == 1)
		enter_text(sel[0], 0);
	if (in_text == IN_NONE)
		return;
	Look l = *look_now();
	l.field = (uint16_t)kind, l.link = 0;
	deck_begin(deck, _("Field"));
	Text *t = words_own();
	if (marked()) {
		Pos a = first(), b = last();
		caret = text_out(t, a, b);
	}
	para_put(&t->p[caret.p], caret.at, OBJECT, 3, doc_look(deck->pool, &l)), caret.at += 3, anchor = caret;
	deck_end(deck);
	pen_set(0xffff);
	words_changed();
}

/* ---------- the clipboard ---------- */

static struct { Shape *s; int n; Slide **slide; int ns; Text text; int has_text; } kept;   /* (what we put there, as it was here) */

static void kept_free(void)
{
	for (int i = 0; i < kept.n; i++)
		shape_free(&kept.s[i]);
	for (int i = 0; i < kept.ns; i++)
		slide_drop(kept.slide[i]);
	text_clear(&kept.text);
	free(kept.s), free(kept.slide);
	memset(&kept, 0, sizeof kept);
}

static void words_of(const Text *t, Buf *b)
{
	for (int i = 0; i < t->n; i++) {
		const Para *p = &t->p[i];
		if (!p->n)
			continue;
		if (b->n)
			buf_add(b, "\n", 1);
		for (int k = 0; k < p->n; k++)
			if (!strncmp(p->t + k, OBJECT, 3))
				k += 2;
			else
				buf_add(b, p->t + k, 1);
	}
}

void copied_forget(void) { kept_free(); }

/* for other presentations, here or in another window: a small one of what's copied, as its own kind of data (a mark, "s" for
 * shapes or "p" for whole slides, and a .pptx) */
#define OWN "application/x-deskpad-show"
#define MARK "DKPSHOW1"
enum { MARK_N = 9 };

static int temp_name(char *t, size_t n)
{
	const char *dir = getenv("XDG_RUNTIME_DIR");
	snprintf(t, n, "%s/deskpad-show-XXXXXX", dir && *dir ? dir : "/tmp");
	return mkstemp(t);
}

static void copied_own(char what)
{
	Deck *d = deck_new();
	char t[PATH_MAX];
	Buf b = {0};
	d->w = deck->w, d->h = deck->h;
	for (int i = 0; i < kept.ns; i++)
		deck_put(d, i, slide_brought(d, deck, kept.slide[i]));
	if (!kept.ns) {
		Slide *s = slide_new(deck);
		s->design = slide()->design;
		deck_put(d, 0, slide_brought(d, deck, s));
		slide_drop(s);
		for (int i = 0; i < kept.n; i++)
			slide_add(d->slide[0], shape_brought(d, deck, &kept.s[i]));
	}
	int fd = temp_name(t, sizeof t);
	if (fd >= 0) {
		FILE *f = NULL;
		close(fd);
		buf_add(&b, MARK, MARK_N - 1), buf_add(&b, &what, 1);
		if (deckfile_save(d, t, DECK_PPTX) == 0 && (f = fopen(t, "re"))) {
			char p[16384];
			for (size_t k; (k = fread(p, 1, sizeof p, f)) > 0;)
				buf_add(&b, p, k);
			clip_add_own(OWN, b.p, b.n);
		}
		if (f)
			fclose(f);
		unlink(t);
	}
	free(b.p), deck_free(d);
}

void copy(int cut)
{
	if (in_text != IN_NONE) {
		size_t n;
		if (!marked())
			return;
		kept_free();
		char *t = words_taken(&n);
		kept.text = words_copy(), kept.has_text = 1;
		/* (as it looks, for others: through Write's rich text) */
		Doc *d = doc_new();
		Text *b = &d->text[BODY];
		text_clear(b);
		for (int i = 0; i < kept.text.n; i++) {
			Para p = para_copy(&kept.text.p[i]), *q = text_push(b);
			for (int r = 0; r < p.nrun; r++) {
				Look l = deck->pool->look[p.run[r].look];
				l.link = l.link ? doc_word(d, deck->pool->word[l.link]) : 0, l.pic = 0;
				p.run[r].look = doc_look(d, &l);
			}
			Set s = deck->pool->set[p.set];
			if (s.list)
				s.list = (uint16_t)doc_list(d, &deck->pool->list[s.list - 1]);
			s.style = 0, p.set = doc_set(d, &s), p.look = doc_look(d, &deck->pool->look[p.look]);
			para_free(q), *q = p;
		}
		size_t rn;
		char *r = rtf_make(d, 0, b->n, &rn);
		clip_set_rich(t, r, rn);
		free(r), free(t), doc_free(d);
		if (cut)
			words_cut(_("Cut"));
		return;
	}
	if (!nsel)
		return;
	Buf b = {0};
	kept_free();
	qsort(sel, (size_t)nsel, sizeof *sel, by_place);
	if (!(kept.s = calloc((size_t)nsel, sizeof *kept.s)))
		abort();
	for (int i = 0; i < nsel; i++)
		kept.s[kept.n++] = shape_copy(shape_at(sel[i])), words_of(&shape_at(sel[i])->text, &b);
	const Shape *one = shape_at(sel[0]);
	if (!b.n && nsel == 1 && one->pic && !strcmp(deck->pool->pic[one->pic - 1].kind, "png")) {   /* (a picture alone: as one, for anyone) */
		clip_set_png(deck->pool->pic[one->pic - 1].data, deck->pool->pic[one->pic - 1].n);
	} else {
		if (!b.n)
			buf_add(&b, *one->name ? one->name : " ", *one->name ? strlen(one->name) : 1);
		clip_set_text(b.p);
	}
	copied_own('s');
	free(b.p);
	if (cut) {
		deck_begin(deck, _("Cut"));
		Slide *s = own();
		for (int i = nsel - 1; i >= 0; i--)
			slide_cut(s, sel[i]);
		deck_end(deck), nsel = 0;
	}
	refresh();
}

static int plainly;
static void slides_in(const Deck *from, Slide *const *q, int n);

static void as_text(const char *s, size_t n)
{
	Buf o = {0};
	if (!s || !n)
		return;
	for (size_t i = 0; i < n; i++)
		if (s[i] == '\r')
			buf_add(&o, "\n", s[i + 1] == '\n' && i + 1 < n ? 0 : 1);
		else if ((unsigned char)s[i] >= 32 || s[i] == '\n' || s[i] == '\t')
			buf_add(&o, s + i, 1);
	while (o.n && o.p[o.n - 1] == '\n')
		o.p[--o.n] = 0;
	if (!o.n)
		return;
	if (in_text == IN_NONE) {   /* (into the one chosen, or a text box of its own) */
		if (nsel == 1 && shape_at(sel[0])->kind == SH_SHAPE)
			enter_text(sel[0], 0);
		else
			thing_new(SH_SHAPE, "text", 0, deck->w * 0.25, deck->h * 0.4, deck->w / 2, 30);
	}
	words_type(o.p, (int)o.n);
	free(o.p);
}

static void kept_put(void)
{
	leave_text();
	int same = 0;   /* (over what it was copied from: a little off) */
	for (int i = 0; i < slide()->n; i++)
		same |= fabs(shape_at(i)->x - kept.s[0].x) < 0.5 && fabs(shape_at(i)->y - kept.s[0].y) < 0.5;
	put_copies(kept.s, kept.n, same ? 12 : 0, _("Paste"));
	if (same)
		for (int i = 0; i < kept.n; i++)
			kept.s[i].x += 12, kept.s[i].y += 12;
}

static void got_png(const char *d, size_t n)
{
	if (d && n)
		picture_put(d, n);
}

static void got_rtf(const char *d, size_t n)
{
	Doc *f = d && n > 5 && !memcmp(d, "{\\rtf", 5) ? doc_new() : NULL;
	int read = f && rtf_load(f, d, n) == 0;
	if (read)   /* (nor changes on the record: as they'd be) */
		rev_all(f, 1), doc_forget(f);
	while (read && cells_out(f, 1))   /* (nor a table in a cell: its text) */
		;
	for (int i = 0; read && i < f->text[BODY].n; i++)   /* (a slide has no footnotes) */
		para_unnoted(f, &f->text[BODY].p[i], 1);
	if (read && (in_text != IN_NONE || (nsel == 1 && shape_at(sel[0])->kind == SH_SHAPE))) {
		if (in_text == IN_NONE)
			enter_text(sel[0], 0);
		Text *t = &f->text[BODY];
		if (t->n > 1 && !t->p[t->n - 1].n)
			para_free(&t->p[--t->n]);
		words_put(t, f);
	} else
		(void)clip_paste_text(as_text);
	doc_free(f);
}

static void got_text(const char *s, size_t n)
{
	if (!s || !n) {
		if (!plainly)
			(void)clip_paste_png(got_png);
	} else if (plainly || clip_paste_rtf(got_rtf) != 0)
		as_text(s, n);
}

static void others(void)   /* (what every program puts there) */
{
	if (clip_paste_text(got_text) != 0 && !plainly)
		(void)clip_paste_png(got_png);
}

static void got_own(const char *s, size_t n)
{
	char t[PATH_MAX];
	int k, fd;
	Deck *o = NULL;
	if (s && n > MARK_N && !memcmp(s, MARK, MARK_N - 1) && (fd = temp_name(t, sizeof t)) >= 0) {
		FILE *f = fdopen(fd, "we");
		int ok = f && fwrite(s + MARK_N, 1, n - MARK_N, f) == n - MARK_N;
		if (f ? fclose(f) : close(fd))
			ok = 0;
		o = ok ? deckfile_load(t, &k) : NULL;
		unlink(t);
	}
	if (!o) {
		others();
		return;
	}
	if (s[MARK_N - 1] == 'p') {
		if (fabs(o->w - deck->w) > 0.5 || fabs(o->h - deck->h) > 0.5)
			deck_fit(o, deck->w, deck->h);
		slides_in(o, o->slide, o->n);
	} else {
		const Slide *q = o->slide[0];
		Shape *c = calloc((size_t)q->n + 1, sizeof *c);
		if (!c)
			abort();
		for (int i = 0; i < q->n; i++)
			c[i] = shape_brought(deck, o, &q->s[i]);
		leave_text();
		put_copies(c, q->n, 0, _("Paste"));
		for (int i = 0; i < q->n; i++)
			shape_free(&c[i]);
		free(c);
	}
	deck_free(o);
}

void paste(int plain)
{
	plainly = plain;
	if (!plain && clip_is_mine() && (kept.ns || kept.n || (kept.has_text && in_text != IN_NONE))) {
		if (kept.ns)
			slides_in(deck, kept.slide, kept.ns);
		else if (kept.n)
			kept_put();
		else
			words_put(&kept.text, deck->pool);
	} else if (plain || clip_paste_own(OWN, got_own) != 0)
		others();
}

void undo(int redo, int times)
{
	int some = 0;
	double w = deck->w, h = deck->h;
	while (times-- > 0 && deck_undo(deck, redo))
		some = 1;
	if (!some)
		return;
	if (deck->at >= deck->n)
		deck->at = deck->n - 1;
	if (deck->w != w || deck->h != h)
		design_closed();
	nsel = 0;
	if (in_text >= slide()->n || (in_text >= 0 && !shape_at(in_text)->text.n))
		in_text = IN_NONE;
	if (in_text != IN_NONE) {
		const Text *t = words();
		if (in_text >= 0)
			picked_only(in_text);
		caret.p = caret.p >= t->n ? t->n - 1 : caret.p, caret.at = caret.at > t->p[caret.p].n ? t->p[caret.p].n : caret.at;
		while (caret.at > 0 && caret.at < t->p[caret.p].n && ((unsigned char)t->p[caret.p].t[caret.at] & 0xc0) == 0x80)
			caret.at--;
		words_go(caret, 0);
	}
	panel_only(deck->at);
	refresh();
}

/* ---------- slides ---------- */

void slide_go(int i)
{
	if (i < 0 || i >= deck->n)
		return;
	leave_text();
	nsel = 0, deck->at = i;
	panel_only(i), panel_show(i);
	refresh();
}

void slides_new(int layout)
{
	leave_text();
	const Slide *o = slide();
	int first_ = o->layout == LAY_TITLE && deck->at == 0;
	if (layout < 0)
		layout = first_ || o->layout == LAY_EMPTY ? LAY_CONTENT : o->layout;
	deck_begin(deck, _("New Slide"));
	Slide *s = slide_new(deck);
	s->design = o->design, s->trans = o->trans, s->secs = o->secs, s->stay = o->stay;
	slide_lay(deck, s, layout);
	deck_put(deck, deck->at + 1, s);
	deck_end(deck);
	slide_go(deck->at + 1);
}

/* those chosen beside the slide, or the one there is */
static int each(int *out)
{
	int n = 0;
	for (int i = 0; i < deck->n; i++)
		if (chosen_slides && chosen_slides[i])
			out[n++] = i;
	if (!n)
		out[n++] = deck->at;
	return n;
}

void slides_copy(int cut)
{
	int *w = malloc((size_t)deck->n * sizeof *w), n;
	Buf b = {0};
	if (!w)
		abort();
	leave_text();
	n = each(w);
	kept_free();
	if (!(kept.slide = calloc((size_t)n, sizeof *kept.slide)))
		abort();
	for (int i = 0; i < n; i++) {
		kept.slide[kept.ns++] = slide_copy(deck, deck->slide[w[i]]);
		for (int k = 0; k < deck->slide[w[i]]->n; k++)
			words_of(&deck->slide[w[i]]->s[k].text, &b);
	}
	if (!b.n)
		buf_add(&b, _("Slides"), strlen(_("Slides")));
	clip_set_text(b.p), copied_own('p');
	free(b.p), free(w);
	if (cut)
		slides_delete();
}

static void slides_in(const Deck *from, Slide *const *q, int n)   /* (after this one) */
{
	leave_text();
	int at = deck->at;
	deck_begin(deck, _("Paste"));
	for (int i = 0; i < n; i++)
		deck_put(deck, at + 1 + i, slide_brought(deck, from, q[i]));
	deck_end(deck);
	slide_go(at + 1);
	for (int i = 1; i < n; i++)
		chosen_slides[at + 1 + i] = 1;
	refresh();
}

void slides_delete(void)
{
	int *w = malloc((size_t)deck->n * sizeof *w), n;
	if (!w)
		abort();
	leave_text();
	n = each(w);
	int design = slide()->design;
	deck_begin(deck, _("Delete Slide"));
	for (int i = n - 1; i >= 0; i--)
		deck_take(deck, w[i]);
	if (!deck->n) {   /* (never none) */
		Slide *s = slide_new(deck);
		s->design = design, slide_lay(deck, s, LAY_TITLE), deck_put(deck, 0, s);
	}
	int to = w[0] < deck->n ? w[0] : deck->n - 1;
	deck->at = to;
	deck_end(deck);
	free(w);
	slide_go(to);
}

void slides_duplicate(void)
{
	int *w = malloc((size_t)deck->n * sizeof *w), n;
	if (!w)
		abort();
	leave_text();
	n = each(w);
	int at = w[n - 1] + 1;
	deck_begin(deck, _("Duplicate"));
	for (int i = 0; i < n; i++)
		deck_put(deck, at + i, slide_brought(deck, deck, deck->slide[w[i]]));
	deck_end(deck);
	free(w);
	slide_go(at);
	for (int i = 1; i < n; i++)
		chosen_slides[at + i] = 1;
	refresh();
}

void slides_hide(void)
{
	int *w = malloc((size_t)deck->n * sizeof *w), n;
	if (!w)
		abort();
	n = each(w);
	int hide = !deck->slide[w[0]]->hidden;
	deck_begin(deck, _("Hide Slide"));
	for (int i = 0; i < n; i++)
		deck_own(deck, w[i])->hidden = hide;
	deck_end(deck);
	free(w);
	refresh();
}

void slides_layout(int layout)
{
	int *w = malloc((size_t)deck->n * sizeof *w), n;
	if (!w)
		abort();
	leave_text();
	n = each(w);
	deck_begin(deck, _("Layout"));
	for (int i = 0; i < n; i++)
		slide_lay(deck, deck_own(deck, w[i]), layout);
	deck_end(deck);
	free(w), nsel = 0;
	refresh();
}

void slides_move(int to)
{
	int *w = malloc((size_t)deck->n * sizeof *w), n, before = 0;
	if (!w)
		abort();
	leave_text();
	n = each(w);
	for (int i = 0; i < n; i++)
		before += w[i] < to;
	int at = to - before, same = 1;
	for (int i = 0; i < n; i++)
		same &= w[i] == at + i;
	if (!same) {
		deck_begin(deck, _("Move Slide"));
		Slide **m = malloc((size_t)deck->n * sizeof *m);
		if (!m)
			abort();
		int k = 0, o = 0, q = 0;   /* (the others in order, with these among them from there) */
		for (int i = 0; i < deck->n; i++) {
			if (k == at)
				while (q < n)
					m[k++] = deck->slide[w[q++]];
			while (o < deck->n) {
				int mine = 0;
				for (int j = 0; j < n; j++)
					mine |= w[j] == o;
				if (!mine)
					break;
				o++;
			}
			if (o < deck->n && k < deck->n)
				m[k++] = deck->slide[o++];
		}
		while (q < n && k < deck->n)
			m[k++] = deck->slide[w[q++]];
		memcpy(deck->slide, m, (size_t)deck->n * sizeof *m);
		free(m);
		deck->serial++;
		deck_end(deck);
	}
	free(w);
	slide_go(at);
	for (int i = 1; i < n; i++)
		chosen_slides[at + i] = 1;
	refresh();
}

/* ---------- tables ---------- */

int table_now(int *r, int *c)
{
	int i = in_text >= 0 ? in_text : nsel == 1 ? sel[0] : IN_NONE;
	if (i < 0 || !shape_at(i)->table)
		return IN_NONE;
	*r = in_text >= 0 ? words()->p[caret.p].row : -1, *c = in_text >= 0 ? words()->p[caret.p].col : -1;
	return i;
}

/* made again with its rows and columns from elsewhere: row[], col[] say which of the old ones each is like (-1 - i: a new one like i) */
static void table_again(int i, const char *what, const int *row, int rows, const int *col, int cols, int go_r, int go_c)
{
	deck_begin(deck, what);
	Shape *s = &own()->s[i];
	const Table *o = s->table;
	Table *n = table_new(rows, cols, 0);
	Text t = {0};
#define OLD(v) ((v) < 0 ? -1 - (v) : (v))
	n->line = o->line, n->color = o->color, n->pad = o->pad, n->head = o->head;
	for (int c = 0; c < cols; c++)
		n->width[c] = o->width[OLD(col[c])];
	for (int r = 0; r < rows; r++) {
		n->height[r] = o->height[OLD(row[r])];
		for (int c = 0; c < cols; c++) {
			const CellLook *k = cell_of(o, OLD(row[r]), OLD(col[c]));
			*cell_of(n, r, c) = (CellLook){1, 1, 0, k->valign, k->fill};
		}
	}
	for (int r = 0; r < rows; r++)   /* (what's joined, where all of it is still there) */
		for (int c = 0; c < cols; c++) {
			if (row[r] < 0 || col[c] < 0)
				continue;
			const CellLook *k = cell_of(o, row[r], col[c]);
			if (k->gone || (k->across < 2 && k->down < 2))
				continue;
			int a = 0, d = 0;
			while (c + a < cols && OLD(col[c + a]) < col[c] + k->across)
				a++;
			while (r + d < rows && OLD(row[r + d]) < row[r] + k->down)
				d++;
			CellLook *m = cell_of(n, r, c);
			m->across = (uint8_t)(a < 1 ? 1 : a), m->down = (uint8_t)(d < 1 ? 1 : d);
			for (int y = r; y < r + m->down; y++)
				for (int x = c; x < c + m->across; x++)
					if (y != r || x != c)
						cell_of(n, y, x)->gone = 1;
		}
	int at = 0;
	for (int r = 0; r < rows; r++)
		for (int c = 0; c < cols; c++) {
			int some = 0;
			if (cell_of(n, r, c)->gone)
				continue;
			if (r == go_r && c == go_c)
				at = t.n;
			for (int k = 0; k < s->text.n; k++) {
				const Para *p = &s->text.p[k];
				if (p->row != OLD(row[r]) || p->col != OLD(col[c]) || (some && (row[r] < 0 || col[c] < 0)))
					continue;
				Para *q = text_push(&t);
				para_free(q), *q = para_copy(p), q->row = (int16_t)r, q->col = (int16_t)c, some = 1;
				if (row[r] < 0 || col[c] < 0)
					para_cut(q, 0, q->n);
			}
			if (!some) {
				Para *q = text_push(&t);
				q->look = s->text.p[0].look, q->set = s->text.p[0].set, q->row = (int16_t)r, q->col = (int16_t)c, q->table = 1;
			}
		}
	table_free(s->table), text_clear(&s->text);
	s->table = n, s->text = t;
	shape_settle(deck, s);
	deck_end(deck);
	in_text = i, picked_only(i), caret = anchor = (Pos){at, 0}, at_end = 0, pen_set(0xffff);
	refresh();
}

static void rows_or_cols(int how, int cols)
{
	int r, c, i = table_now(&r, &c);
	if (i < 0 || r < 0)
		return;
	const Table *t = shape_at(i)->table;
	int n = cols ? t->cols : t->rows, m = cols ? t->rows : t->cols, at = cols ? c : r, k = 0;
	if (how == 0 && n == 1) {
		leave_text(), picked_only(i), delete_picked();
		return;
	}
	if (how && n >= 100)
		return;
	int *a = malloc((size_t)(n + 1) * sizeof *a), *b = malloc((size_t)m * sizeof *b);
	if (!a || !b)
		abort();
	for (int j = 0; j < n; j++) {
		if (j == at && how < 0)
			a[k++] = -1 - j;
		if (j != at || how)
			a[k++] = j;
		if (j == at && how > 0)
			a[k++] = -1 - j;
	}
	for (int j = 0; j < m; j++)
		b[j] = j;
	int go_ = how > 0 ? at + 1 : how < 0 ? at : at >= k ? k - 1 : at;
	if (cols)
		table_again(i, how ? _("Insert Column") : _("Delete Column"), b, m, a, k, r, go_);
	else
		table_again(i, how ? _("Insert Row") : _("Delete Row"), a, k, b, m, go_, how ? (int)0 : c);
	free(a), free(b);
}
void table_rows(int how) { rows_or_cols(how, 0); }
void table_cols(int how) { rows_or_cols(how, 1); }

static void cells_marked(const Text *t, int *r0, int *c0, int *r1, int *c1)
{
	const Para *a = &t->p[first().p], *b = &t->p[last().p];
	*r0 = a->row < b->row ? a->row : b->row, *r1 = a->row > b->row ? a->row : b->row, *c0 = a->col < b->col ? a->col : b->col, *c1 = a->col > b->col ? a->col : b->col;
}

void table_fill(uint32_t f)
{
	int r, c, i = table_now(&r, &c), r0 = 0, c0 = 0, r1, c1;
	if (i < 0)
		return;
	r1 = shape_at(i)->table->rows - 1, c1 = shape_at(i)->table->cols - 1;
	if (r >= 0)
		cells_marked(words(), &r0, &c0, &r1, &c1);
	deck_begin(deck, _("Fill Color"));
	Table *t = own()->s[i].table;
	for (int y = r0; y <= r1; y++)
		for (int x = c0; x <= c1; x++)
			cell_of(t, y, x)->fill = f;
	deck_end(deck);
	refresh();
}

void table_merge(void)
{
	int r, c, i = table_now(&r, &c), r0, c0, r1, c1;
	if (i < 0 || r < 0)
		return;
	const Table *o = shape_at(i)->table;
	cells_marked(words(), &r0, &c0, &r1, &c1);
	for (int again = 1; again;) {   /* (all of whatever's joined already and only partly in) */
		again = 0;
		for (int y = 0; y < o->rows; y++)
			for (int x = 0; x < o->cols; x++) {
				const CellLook *k = cell_of(o, y, x);
				if (k->gone || y > r1 || x > c1 || y + k->down <= r0 || x + k->across <= c0)
					continue;
				if (y < r0) r0 = y, again = 1;
				if (x < c0) c0 = x, again = 1;
				if (y + k->down - 1 > r1) r1 = y + k->down - 1, again = 1;
				if (x + k->across - 1 > c1) c1 = x + k->across - 1, again = 1;
			}
	}
	if (r0 == r1 && c0 == c1)
		return;
	deck_begin(deck, _("Merge Cells"));
	Shape *s = &own()->s[i];
	Table *t = s->table;
	Text n = {0};
	int put = 0;
	for (int k = 0; k < s->text.n; k++) {   /* (their words, one after another, in the first) */
		Para *p = &s->text.p[k];
		int in = p->row >= r0 && p->row <= r1 && p->col >= c0 && p->col <= c1;
		if (in && !(p->row == r0 && p->col == c0))
			continue;
		Para *q = text_push(&n);
		para_free(q), *q = para_copy(p);
		if (in && !put && (k + 1 == s->text.n || s->text.p[k + 1].row != r0 || s->text.p[k + 1].col != c0)) {
			put = 1;
			for (int j = 0; j < s->text.n; j++) {
				const Para *e = &s->text.p[j];
				if (e->row < r0 || e->row > r1 || e->col < c0 || e->col > c1 || (e->row == r0 && e->col == c0) || !e->n)
					continue;
				q = text_push(&n);
				para_free(q), *q = para_copy(e), q->row = (int16_t)r0, q->col = (int16_t)c0;
			}
		}
	}
	text_clear(&s->text), s->text = n;
	for (int y = r0; y <= r1; y++)
		for (int x = c0; x <= c1; x++)
			cell_of(t, y, x)->gone = 1, cell_of(t, y, x)->across = cell_of(t, y, x)->down = 1;
	CellLook *k = cell_of(t, r0, c0);
	k->gone = 0, k->across = (uint8_t)(c1 - c0 + 1), k->down = (uint8_t)(r1 - r0 + 1);
	for (int j = 0; j < s->text.n; j++)
		if (s->text.p[j].row == r0 && s->text.p[j].col == c0) {
			caret = anchor = (Pos){j, 0};
			break;
		}
	shape_settle(deck, s);
	deck_end(deck);
	refresh();
}

void table_split(void)
{
	int r, c, i = table_now(&r, &c);
	if (i < 0 || r < 0)
		return;
	const CellLook *k = cell_of(shape_at(i)->table, r, c);
	if (k->across < 2 && k->down < 2)
		return;
	deck_begin(deck, _("Split Cells"));
	Shape *s = &own()->s[i];
	Table *t = s->table;
	CellLook *o = cell_of(t, r, c);
	int a = o->across, d = o->down;
	uint32_t f = o->fill;
	Text n = {0};
	for (int y = r; y < r + d; y++)
		for (int x = c; x < c + a; x++)
			*cell_of(t, y, x) = (CellLook){1, 1, 0, o->valign, f};
	for (int y = 0; y < t->rows; y++)
		for (int x = 0; x < t->cols; x++) {
			int some = 0;
			for (int j = 0; j < s->text.n; j++)
				if (s->text.p[j].row == y && s->text.p[j].col == x) {
					Para *q = text_push(&n);
					para_free(q), *q = para_copy(&s->text.p[j]), some = 1;
				}
			if (!some && !cell_of(t, y, x)->gone) {
				Para *q = text_push(&n);
				q->look = s->text.p[caret.p].look, q->set = s->text.p[caret.p].set, q->row = (int16_t)y, q->col = (int16_t)x, q->table = 1;
			}
		}
	text_clear(&s->text), s->text = n;
	for (int j = 0; j < s->text.n; j++)
		if (s->text.p[j].row == r && s->text.p[j].col == c) {
			caret = anchor = (Pos){j, 0};
			break;
		}
	shape_settle(deck, s);
	deck_end(deck);
	refresh();
}

/* ---------- finding ---------- */

static int hit(const char *t, int n, int at, const char *w, int same_)   /* (how long what's there is, when it's that) */
{
	int i = at, l, m;
	for (const char *p = w; *p; p += m) {
		if (i >= n)
			return 0;
		uint32_t a = utf8_get(t + i, n - i, &l), b = utf8_get(p, (int)strlen(p), &m);
		if (a != b && (same_ || towlower((wint_t)a) != towlower((wint_t)b)))
			return 0;
		i += l;
	}
	return i - at;
}

typedef struct { int slide, s, p, at; } Found;   /* (s: IN_NOTES after the slide's shapes) */
static const Text *found_text(const Found *f) { const Slide *s = deck->slide[f->slide]; return f->s == IN_NOTES ? &s->notes : &s->s[f->s].text; }

static int found_step(Found *f)   /* (to the next paragraph; 0: round to the first) */
{
	const Slide *s = deck->slide[f->slide];
	f->at = 0;
	if (f->s != IN_NOTES || f->p + 1 < s->notes.n)
		if (f->p + 1 < found_text(f)->n) {
			f->p++;
			return 1;
		}
	f->p = 0;
	for (;;) {
		if (f->s == IN_NOTES) {
			f->slide++, f->s = 0;
			if (f->slide >= deck->n) {
				f->slide = 0;
				if (!deck->slide[0]->n)
					f->s = IN_NOTES;
				return 0;
			}
			s = deck->slide[f->slide];
			if (!s->n)
				f->s = IN_NOTES;
		} else if (++f->s >= s->n)
			f->s = IN_NOTES;
		if (found_text(f)->n)
			return 1;
	}
}

static void found_show(const Found *f, int len)
{
	if (f->slide != deck->at)
		slide_go(f->slide);
	if (f->s == IN_NOTES) {
		if (in_text != IN_NOTES)
			leave_text(), nsel = 0, in_text = IN_NOTES;
	} else if (in_text != f->s)
		enter_text(f->s, 0);
	anchor = (Pos){f->p, f->at}, caret = (Pos){f->p, f->at + len}, at_end = 0, pen_set(0xffff);
	refresh();
}

void find_go(const char *what, int same_, int back)
{
	Found f = {deck->at, in_text == IN_NONE ? slide()->n ? 0 : IN_NOTES : in_text, in_text == IN_NONE ? 0 : last().p, in_text == IN_NONE ? 0 : last().at}, from = f, best = {-1, 0, 0, 0};
	int round_ = 0, blen = 0;
	if (!*what)
		return;
	if (back)
		from = (Found){deck->at, f.s, in_text == IN_NONE ? 0 : first().p, in_text == IN_NONE ? 0 : first().at}, f = (Found){0, deck->slide[0]->n ? 0 : IN_NOTES, 0, 0};
	for (;;) {
		const Text *t = found_text(&f);
		if (f.p < t->n) {
			const Para *p = &t->p[f.p];
			for (int i = f.at, l; i < p->n; i += l) {
				int n = hit(p->t, p->n, i, what, same_);
				(void)utf8_get(p->t + i, p->n - i, &l);
				if (!n)
					continue;
				if (!back) {
					f.at = i, found_show(&f, n);
					return;
				}
				int before = f.slide < from.slide || (f.slide == from.slide && ((unsigned)f.s < (unsigned)from.s || (f.s == from.s && (f.p < from.p || (f.p == from.p && i < from.at)))));
				if (!before && best.slide >= 0 && !round_)
					goto done;
				if (!before)
					round_ = 1;   /* (none before: the very last) */
				best = f, best.at = i, blen = n;
			}
		}
		if (!found_step(&f)) {
			if (back || round_++)
				break;
		}
	}
done:
	if (best.slide >= 0) {
		found_show(&best, blen);
		return;
	}
	char t[400];
	snprintf(t, sizeof t, _("\"%.200s\" wasn't found."), what);
	ui_message(_("Find"), t);
}

int replace_one(const char *what, const char *with, int same_)
{
	int some = 0;
	if (in_text != IN_NONE && marked() && first().p == last().p) {
		const Para *p = &words()->p[first().p];
		if (hit(p->t, p->n, first().at, what, same_) == last().at - first().at) {
			uint16_t k = para_look_at(p, first().at);
			deck_begin(deck, _("Replace"));
			Pos a = first(), b = last();
			Text *t = words_own();
			caret = anchor = text_out(t, a, b);
			if (*with)
				caret = anchor = text_in(t, caret, with, (int)strlen(with), k);
			deck_end(deck);
			words_changed(), some = 1;
		}
	}
	find_go(what, same_, 0);
	return some;
}

int replace_all(const char *what, const char *with, int same_)
{
	int n = 0, wl = (int)strlen(with);
	if (!*what)
		return 0;
	leave_text();
	deck_begin(deck, _("Replace"));
	for (int i = 0; i < deck->n; i++)
		for (int k = 0; k <= deck->slide[i]->n; k++) {
			const Text *t = k < deck->slide[i]->n ? &deck->slide[i]->s[k].text : &deck->slide[i]->notes;
			int here = 0;
			for (int p = 0; p < t->n && !here; p++)
				for (int a = 0, l; a < t->p[p].n && !here; a += l)
					here = hit(t->p[p].t, t->p[p].n, a, what, same_) > 0, (void)utf8_get(t->p[p].t + a, t->p[p].n - a, &l);
			if (!here)
				continue;
			Slide *s = deck_own(deck, i);
			Text *w = k < s->n ? &s->s[k].text : &s->notes;
			for (int p = 0; p < w->n; p++)
				for (int a = 0, l; a < w->p[p].n;) {
					int m = hit(w->p[p].t, w->p[p].n, a, what, same_);
					(void)utf8_get(w->p[p].t + a, w->p[p].n - a, &l);
					if (!m) {
						a += l;
						continue;
					}
					uint16_t lk = para_look_at(&w->p[p], a);
					para_cut(&w->p[p], a, a + m), para_put(&w->p[p], a, with, wl, lk), a += wl, n++;
				}
			if (k < s->n)
				shape_settle(deck, &s->s[k]);
		}
	deck_end(deck);
	refresh();
	return n;
}
