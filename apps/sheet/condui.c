/* Conditional Formatting: the rules on the cells chosen, in a list, and all of the one lit beneath it. They're worked on
 * apart, and put on the sheet by OK or Apply. */
#include "../../common/i18n.h"
#include "sheet.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LEN(a) ((int)(sizeof(a) / sizeof *(a)))

enum { W = 580, H = 474, LIST_W = 440, SET_W = 182, SET_H = 17 };

static UiWindow *box;
static Tab work, was;                    /* (only their rules: the sheet's, being changed; as they were on it) */
static int on_slot, at = -1, filling, changed;   /* (at: the rule lit; filling: the box being set from it) */
static long as_of;
static Rect sel;
static int *lines, nlines;               /* (which rule each of the list's is) */
static Widget *list, *all_c, *del_b, *up_b, *down_b, *places_e, *kind_c, *op_c, *a_e, *and_l, *b_e, *pct_c, *flag_c[4], *fill_l, *fill_b, *ink_l, *ink_b, *see, *col_l[3], *col_b[3], *sets, *hide_c, *back_c, *stop_c;
static Widget *picking;                  /* (whose colour the palette's for) */

static RGB rgb(uint32_t c) { return (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c}; }
static Cond *lit(void) { return at >= 0 && at < work.ncond ? &work.cond[at] : NULL; }

static const char *const kinds[] = {N_("Its value"), N_("A formula"), N_("Its text"), N_("Empty or not"), N_("Errors"), N_("A date"), N_("The highest or lowest"), N_("Above or below the average"), N_("Repeated or not"),
	N_("Color scale"), N_("Data bars"), N_("Icons")};
static const char *const value_ops[] = {N_("is between"), N_("isn't between"), N_("is"), N_("isn't"), N_("is more than"), N_("is less than"), N_("is at least"), N_("is at most")};
static const char *const text_ops[] = {N_("contains"), N_("doesn't contain"), N_("begins with"), N_("ends with")};
static const char *const date_ops[] = {N_("Today"), N_("Yesterday"), N_("Tomorrow"), N_("The last 7 days"), N_("This week"), N_("Last week"), N_("Next week"), N_("This month"), N_("Last month"), N_("Next month")};
static const char *const blank_ops[] = {N_("Empty"), N_("Not empty")}, *const error_ops[] = {N_("An error"), N_("Not an error")}, *const twice_ops[] = {N_("There more than once"), N_("There only once")};
static const char *const top_ops[] = {N_("Highest"), N_("Lowest")}, *const mean_ops[] = {N_("Above the average"), N_("Below the average"), N_("The average or above"), N_("The average or below")};

static int ops_of(int kind, const char *const **v)
{
	switch (kind) {
	case CF_CELL: *v = value_ops; return LEN(value_ops);
	case CF_TEXT: *v = text_ops; return LEN(text_ops);
	case CF_BLANK: *v = blank_ops; return 2;
	case CF_ERROR: *v = error_ops; return 2;
	case CF_DATE: *v = date_ops; return LEN(date_ops);
	case CF_TOP: *v = top_ops; return 2;
	case CF_AVERAGE: *v = mean_ops; return 4;
	case CF_TWICE: *v = twice_ops; return 2;
	default: *v = NULL; return 0;
	}
}

/* ---------- what's typed, and what it says ---------- */

static char *formula_shown(const Cond *c, int i)   /* (a number or a text as it is, anything else after an =; malloc'd) */
{
	uint32_t f = c->f[i];
	int r, col;
	if (!f)
		return strdup("");
	cond_corner(c, &r, &col);
	char *t = formula_text(book, f - 1, r, GC(on_slot, col), D_LOCAL), *o;
	const Formula *k = &book->f[f - 1];
	if (c->kind != CF_FORMULA && !k->opaque && ((k->n == 1 && k->code[0].op == O_NUM) || (k->n == 2 && k->code[0].op == O_NUM && k->code[1].op == O_NEG)))
		return t;
	if (c->kind != CF_FORMULA && !k->opaque && k->n == 1 && k->code[0].op == O_STR) {
		free(t);
		return strdup(book->str[(uint32_t)k->code[0].a]);
	}
	if (!(o = malloc(strlen(t) + 2)))
		abort();
	sprintf(o, "=%s", t), free(t);
	return o;
}

static int formula_typed(Cond *c, int i, const char *t)   /* (0: it isn't one) */
{
	char *o = NULL, fm[80];
	Val v;
	int ok;
	while (*t == ' ')
		t++;
	if (!*t)
		return c->f[i] = 0;
	if (*t == '=' || c->kind == CF_FORMULA)
		return cond_formula(book, c, on_slot, i, t + (*t == '='), D_LOCAL);
	if (parse_typed(book, t, &v, fm, sizeof fm) && v.t == T_NUM) {   /* (a date is one too) */
		char n[40];
		return cond_formula(book, c, on_slot, i, num_text(v.d, n, sizeof n), D_XLSX);
	}
	if (!(o = malloc(2 * strlen(t) + 3)))
		abort();
	size_t k = 0;
	o[k++] = '"';
	for (const char *p = t; *p; p++) {
		if (*p == '"')
			o[k++] = '"';
		o[k++] = *p;
	}
	o[k++] = '"', o[k] = 0;
	ok = cond_formula(book, c, on_slot, i, o, D_XLSX);
	free(o);
	return ok;
}

static int places_shown(const Cond *c, char *out, size_t n)
{
	size_t k = 0;
	int i = 0;
	*out = 0;
	for (; i < c->nq && k + 60 < n; i++) {
		char a[16], z[16];
		const Rect *q = &c->q[i];
		cell_name(a, sizeof a, q->r0, q->c0), cell_name(z, sizeof z, q->r1, q->c1);
		k += (size_t)snprintf(out + k, n - k, "%s%s", i ? "; " : "", a);
		if (strcmp(a, z))
			k += (size_t)snprintf(out + k, n - k, ":%s", z);
	}
	return i == c->nq;   /* (all of them) */
}

static void rule_shown(const Cond *c, char *out, size_t n)
{
	const char *const *ops;
	int m = ops_of(c->kind, &ops), op = c->op;
	char where[80];
	char *a = c->kind == CF_TEXT ? strdup(c->text ? c->text : "") : c->kind <= CF_FORMULA ? formula_shown(c, 0) : strdup(""), *b = c->kind == CF_CELL && op <= CO_OUTSIDE ? formula_shown(c, 1) : NULL;
	places_shown(c, where, sizeof where);
	if (c->kind == CF_TEXT && !c->text)
		free(a), a = formula_shown(c, 0);
	if (c->kind == CF_TOP)
		free(a), a = malloc(24), a ? (void)sprintf(a, c->op & CO_PERCENT ? "%d%%" : "%d", c->n) : abort(), op &= 1;
	if (b)
		setf(out, n, "%s:  %s %s %s %s %s", where, _(kinds[c->kind]), _(ops[op]), a, _("and"), b);
	else if (c->kind == CF_CELL || c->kind == CF_TEXT)
		setf(out, n, "%s:  %s %s %s", where, _(kinds[c->kind]), _(ops[op]), a);
	else
		setf(out, n, "%s:  %s %s", where, m && op < m ? _(ops[op]) : _(kinds[c->kind]), a);
	free(a), free(b);
}

/* ---------- the list ---------- */

static int touches(const Cond *c)
{
	for (int i = 0; i < c->nq; i++)
		if (c->q[i].r0 <= sel.r1 && c->q[i].r1 >= sel.r0 && c->q[i].c0 <= sel.c1 && c->q[i].c1 >= sel.c0)
			return 1;
	return 0;
}

static void listed(void)
{
	char (*t)[400] = calloc((size_t)work.ncond + 1, sizeof *t);
	const char **v = calloc((size_t)work.ncond + 1, sizeof *v);
	free(lines);
	if (!(lines = calloc((size_t)work.ncond + 1, sizeof *lines)) || !t || !v)
		abort();
	nlines = 0, list->value = -1;
	for (int i = 0; i < work.ncond; i++) {
		if (!all_c->value && i != at && !touches(&work.cond[i]))
			continue;
		rule_shown(&work.cond[i], t[nlines], sizeof *t);
		list->value = i == at ? nlines : list->value;
		v[nlines] = t[nlines], lines[nlines++] = i;
	}
	int now = list->value;
	ui_set_items(list, v, nlines), list->value = now;
	if (now >= 0)
		ui_list_show(list, now);
	del_b->disabled = now < 0, up_b->disabled = now < 1, down_b->disabled = now < 0 || now == nlines - 1;
	free(t), free(v);
}

static void said(const Cond *c)   /* (what it's compared with) */
{
	if (!c || c->kind > CF_TEXT)
		return;
	char *f = c->kind == CF_TEXT && c->text ? strdup(c->text) : formula_shown(c, 0), *g = formula_shown(c, 1);
	ui_set_text(a_e, f), ui_set_text(b_e, g);
	free(f), free(g);
}

/* the box as the rule lit has it: only what its kind needs is there */
static void shows(void)
{
	const Cond *c = lit();
	const char *const *ops, *names[12];
	int k = c ? c->kind : -1, m = c ? ops_of(k, &ops) : 0, two = k == CF_CELL && c->op <= CO_OUTSIDE, look = c && k < CF_SCALE;
	filling = 1;
	places_e->disabled = kind_c->disabled = !c;
	char t[1200] = "", n[24];
	if (c && !places_shown(c, t, sizeof t))   /* (more than can be typed over without losing some) */
		places_e->disabled = 1;
	ui_set_text(places_e, t), kind_c->value = k;
	op_c->hidden = !m, a_e->hidden = !(k == CF_CELL || k == CF_FORMULA || k == CF_TEXT || k == CF_TOP), and_l->hidden = b_e->hidden = !two, pct_c->hidden = k != CF_TOP;
	for (int i = 0; i < m; i++)
		names[i] = _(ops[i]);
	if (m)
		ui_set_items(op_c, names, m), op_c->value = k == CF_TOP ? c->op & 1 : c->op;
	a_e->x = m ? 246 : 12, a_e->w = k == CF_TOP ? 60 : two ? 130 : W - a_e->x - 12;
	if (k == CF_TOP)
		snprintf(n, sizeof n, "%d", c->n), ui_set_text(a_e, n), pct_c->value = (c->op & CO_PERCENT) != 0;
	else
		said(c);
	static const int flags[4] = {S_BOLD, S_ITALIC, S_UNDER, S_STRIKE};
	for (int i = 0; i < 4; i++)
		flag_c[i]->hidden = !look, flag_c[i]->value = look && c->has & (unsigned)flags[i] && c->look.flags & flags[i];
	fill_l->hidden = fill_b->hidden = ink_l->hidden = ink_b->hidden = see->hidden = stop_c->hidden = !look;
	stop_c->value = look && c->stop;
	for (int i = 0; i < 3; i++)
		col_l[i]->hidden = col_b[i]->hidden = k != CF_SCALE;
	if (k == CF_BAR)
		col_l[0]->hidden = col_b[0]->hidden = 0;
	ui_set_text(col_l[0], k == CF_BAR ? _("Color:") : _("Lowest:"));
	sets->hidden = back_c->hidden = k != CF_ICONS, hide_c->hidden = k != CF_ICONS && k != CF_BAR;
	hide_c->value = c && c->hide, back_c->value = c && c->back;
	hide_c->y = k == CF_BAR ? 302 : 396;
	op_c->disabled = k == CF_TEXT && !c->text;   /* (a text another cell has: its formula says which) */
	filling = 0;
	ui_redraw(box);
}

static void again(void) { changed = 1, cells_stamp++, listed(), ui_redraw(box); }

static void chosen_line(Widget *w)
{
	at = w->value >= 0 && w->value < nlines ? lines[w->value] : -1;
	listed(), shows();
}
static void all_changed(Widget *w) { (void)w, listed(), ui_redraw(box); }

static void look_first(Cond *c)   /* (one that shows, for a new one) */
{
	c->has = S_FILL | S_COLOR, c->look = (Style){.flags = S_FILL | S_COLOR, .fill = 0xffc7ce, .color = 0x9c0006};
}

static void set_is(Cond *c, int s)   /* (as many marks as it has icons, evenly) */
{
	int n = icon_sets[s].n;
	c->icons = s, memset(c->own, 0, sizeof c->own);
	if (c->nmark == n)
		return;
	c->nmark = n;
	for (int i = 0; i < n; i++)
		c->mark[i] = (Mark){.kind = MK_PERCENT, .v = (100 * i + n / 2) / n};
}

static void kind_is(Cond *c, int k)
{
	int before = c->kind;
	c->kind = k, c->op = k == CF_CELL ? CO_GT : 0, c->n = k == CF_TOP ? 10 : 0, c->f[0] = c->f[1] = 0, c->nmark = 0, c->hide = c->back = 0;
	free(c->text), c->text = k == CF_TEXT ? strdup("") : NULL;
	memset(c->own, 0, sizeof c->own);
	if (k < CF_SCALE) {
		if (before >= CF_SCALE)
			look_first(c);
		if (k == CF_CELL)
			cond_formula(book, c, on_slot, 0, "0", D_XLSX);
		cond_set_says(book, c, on_slot);
		return;
	}
	c->has = 0;
	c->mark[0] = (Mark){.kind = MK_MIN}, c->mark[1] = (Mark){.kind = MK_MAX}, c->nmark = 2;
	if (k == CF_SCALE)
		c->mark[1] = (Mark){.kind = MK_PERCENTILE, .v = 50}, c->mark[2] = (Mark){.kind = MK_MAX}, c->nmark = 3, c->color[0] = 0xf8696b, c->color[1] = 0xffeb84, c->color[2] = 0x63be7b;
	else if (k == CF_BAR)
		c->mark[0].kind = MK_AUTO_MIN, c->mark[1].kind = MK_AUTO_MAX, c->color[0] = 0x638ec6, c->color[1] = 0xff0000, c->color[2] = 0, c->smooth = c->axis = 1, c->lo = 0, c->hi = 100;
	else
		c->nmark = 0, set_is(c, 3);
}

static void add(Widget *w)
{
	(void)w;
	at = at < 0 ? 0 : at;   /* (above the one lit) */
	Cond *c = cond_add(&work, at);
	look_first(c), cond_join(c, sel), kind_is(c, CF_CELL);
	again(), shows();
	box->focus = a_e, ui_edit_select(a_e, 0, (int)strlen(a_e->text));
}
static void drop(Widget *w)
{
	int i = list->value;
	(void)w;
	if (!lit())
		return;
	cond_free(lit());
	memmove(work.cond + at, work.cond + at + 1, (size_t)(--work.ncond - at) * sizeof *work.cond);
	at = -1, listed();
	i = i >= nlines ? nlines - 1 : i, at = i >= 0 ? lines[i] : -1;
	again(), shows();
}
static void moves(Widget *w)   /* (past the next one that's in the list) */
{
	int i = list->value, to = w == up_b ? i - 1 : i + 1;
	if (!lit() || to < 0 || to >= nlines)
		return;
	int k = lines[to];
	Cond c = work.cond[at];
	memmove(work.cond + at, work.cond + at + 1, (size_t)(work.ncond - 1 - at) * sizeof c);
	memmove(work.cond + k + 1, work.cond + k, (size_t)(work.ncond - 1 - k) * sizeof c);
	work.cond[k] = c, at = k;
	again();
}

/* ---------- the rule ---------- */

static void places_changed(Widget *w)
{
	Cond *c = lit();
	Cond n = {0};
	if (filling || !c)
		return;
	char t[1200];
	setf(t, sizeof t, "%s", w->text);
	for (char *p = strtok(t, " ;,"); p; p = strtok(NULL, " ;,")) {
		int s;
		Rect q;
		if (!place_parse(book, p, GC(on_slot, 0), D_LOCAL, &s, &q) || s != on_slot) {
			free(n.q);
			return;   /* (not all typed yet) */
		}
		cond_join(&n, q);
	}
	if (!n.nq)
		return;
	free(c->q), c->q = n.q, c->nq = n.nq;
	filling = 1, said(c), filling = 0;   /* (written for another cell now) */
	again();
}

static void rule_changed(Widget *w)
{
	Cond *c = lit();
	if (filling || !c)
		return;
	if (w == kind_c) {
		if (kind_c->value < 0 || kind_c->value == c->kind)
			return;
		kind_is(c, kind_c->value);
	} else if (w == op_c)
		c->op = c->kind == CF_TOP ? (c->op & CO_PERCENT) | op_c->value : op_c->value;
	else if (w == pct_c)
		c->op = (c->op & CO_BOTTOM) | (pct_c->value ? CO_PERCENT : 0);
	else if (w == a_e && c->kind == CF_TOP)
		c->n = atoi(a_e->text) < 1 ? 1 : atoi(a_e->text) > 100000 ? 100000 : atoi(a_e->text);
	else if (w == a_e && c->kind == CF_TEXT && (c->text || *a_e->text != '='))
		free(c->text), c->text = strdup(a_e->text);
	else if (w == a_e || w == b_e)
		formula_typed(c, w == b_e, w->text);
	if (w == hide_c || w == back_c || w == stop_c)
		c->hide = !hide_c->hidden && hide_c->value, c->back = !back_c->hidden && back_c->value, c->stop = c->kind < CF_SCALE && stop_c->value;
	if (w == op_c && c->kind == CF_CELL && c->op <= CO_OUTSIDE && !c->f[1])
		c->f[1] = c->f[0];
	if (c->kind >= CF_TEXT && c->kind < CF_TOP)
		cond_set_says(book, c, on_slot);
	again();
	if (w == kind_c || w == op_c)
		shows();
}

static void flag_changed(Widget *w)
{
	static const int flags[4] = {S_BOLD, S_ITALIC, S_UNDER, S_STRIKE};
	Cond *c = lit();
	for (int i = 0; c && !filling && i < 4; i++)
		if (w == flag_c[i]) {
			c->has = w->value ? c->has | (unsigned)flags[i] : c->has & ~(unsigned)flags[i];
			c->look.flags = (uint16_t)(w->value ? c->look.flags | flags[i] : c->look.flags & ~flags[i]);
		}
	again();
}

static int color_is(const Widget *w, uint32_t *c)   /* (what a button's for has now; 0: nothing) */
{
	const Cond *k = lit();
	if (!k)
		return 0;
	if (w == fill_b || w == ink_b) {
		unsigned f = w == fill_b ? S_FILL : S_COLOR;
		*c = w == fill_b ? k->look.fill : k->look.color;
		return (k->has & f) != 0 && k->look.flags & f;
	}
	int i = w == col_b[0] ? 0 : w == col_b[1] ? 1 : 2;
	if (k->kind == CF_SCALE && k->nmark == 2 && i) {
		*c = k->color[1];
		return i == 2;
	}
	*c = k->color[i];
	return 1;
}
static void swatch_draw(Widget *w, Surface *s)
{
	uint32_t c = 0;
	int some = color_is(w, &c);
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE), bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_RAISED);
	fill(s->pm, w->x + 5, w->y + 5, w->w - 10, w->h - 10, C_DKSHADOW), fill(s->pm, w->x + 6, w->y + 6, w->w - 12, w->h - 12, some ? rgb(c) : C_FACE);
}
static void colored(int v)
{
	Cond *c = lit();
	Widget *w = picking;
	if (!c || !w)
		return;
	if (w == fill_b || w == ink_b) {
		unsigned f = w == fill_b ? S_FILL : S_COLOR;
		c->has = v < 0 ? c->has & ~f : c->has | f, c->look.flags = (uint16_t)(v < 0 ? c->look.flags & ~f : c->look.flags | f);
		*(w == fill_b ? &c->look.fill : &c->look.color) = (uint32_t)(v < 0 ? 0 : v);
	} else if (c->kind == CF_BAR)
		c->color[1] = c->color[1] == c->color[0] ? v < 0 ? 0x638ec6 : (uint32_t)v : c->color[1], c->color[0] = v < 0 ? 0x638ec6 : (uint32_t)v;
	else {   /* (a scale: with no middle it goes straight from one to the other) */
		int i = w == col_b[0] ? 0 : w == col_b[1] ? 1 : 2, two = c->nmark == 2;
		if (i == 1 && v < 0) {
			if (!two)
				c->mark[1] = c->mark[2], c->color[1] = c->color[2], c->nmark = 2;
		} else if (v >= 0) {
			if (i == 1 && two)
				c->mark[2] = c->mark[1], c->color[2] = c->color[1], c->mark[1] = (Mark){.kind = MK_PERCENTILE, .v = 50}, c->nmark = 3;
			c->color[i == 2 ? c->nmark - 1 : i] = (uint32_t)v;
		}
	}
	again();
}
static int swatch_event(Widget *w, XEvent *e)
{
	uint32_t c = 0;
	if (e->type == ButtonPress && e->xbutton.button == Button1 && lit()) {
		int some = color_is(w, &c);
		picking = w;
		palette_open(box, w->x, w->y - 160, w == fill_b || w == col_b[1] ? _("None") : _("Automatic"), some ? (int)c : -1, colored);
	}
	return 1;
}

static void see_draw(Widget *w, Surface *s)
{
	const Cond *c = lit();
	fill(s->pm, w->x, w->y, w->w, w->h, c && c->has & S_FILL ? rgb(c->look.fill) : C_WINDOW), bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	if (!c)
		return;
	unsigned f = c->has & c->look.flags;
	BFont *t = works_font(book->font, 15, (f & S_BOLD) != 0, (f & S_ITALIC) != 0);
	const char *a = _("AaBbYyZz 123");
	int tw = font_width(t, a, -1), x = w->x + (w->w - tw) / 2, y = w->y + (w->h - font_height(t)) / 2 + font_ascent(t);
	RGB k = f & S_COLOR ? rgb(c->look.color) : (RGB){0, 0, 0};
	draw_clip(s, w->x + 2, w->y + 2, w->w - 4, w->h - 4);
	font_draw(t, s, x, y, k, a, -1);
	if (f & S_UNDER)
		fill(s->pm, x, y + 2, tw, 1, k);
	if (f & S_STRIKE)
		fill(s->pm, x, y - font_ascent(t) / 3, tw, 1, k);
	draw_unclip(s);
}

static void sets_draw(Widget *w, Surface *s)   /* (each of the sets, highest first) */
{
	const Cond *c = lit();
	fill(s->pm, w->x, w->y, w->w, w->h, C_WINDOW), bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	if (!c)
		return;
	Paper *p = paper_screen(s, 0, 0, 1);
	for (int i = 0; i < ICON_SETS; i++) {
		int x = w->x + 4 + i / 7 * SET_W, y = w->y + 3 + i % 7 * SET_H, n = icon_sets[i].n;
		if (c->icons == i)
			fill(s->pm, x, y, SET_W - 4, SET_H, C_SELECT), fill(s->pm, x + 1, y + 1, SET_W - 6, SET_H - 2, C_WINDOW);
		for (int k = 0; k < n; k++)
			icon_draw(p, x + 8 + k * 22, y + 2, 13, i, c->back ? k : n - 1 - k);
	}
	paper_free(p);
}
static int sets_event(Widget *w, XEvent *e)
{
	Cond *c = lit();
	if (e->type == ButtonPress && e->xbutton.button == Button1 && c) {
		int i = (e->xbutton.x - w->x - 4) / SET_W * 7 + (e->xbutton.y - w->y - 3) / SET_H;
		if (i >= 0 && i < ICON_SETS && (e->xbutton.y - w->y - 3) / SET_H < 7)
			set_is(c, i), again();
	}
	return 1;
}

/* ---------- the window ---------- */

static void overlay(UiWindow *w, Surface *s) { palette_draw(w, s); }
static void gone(UiWindow *w)
{
	(void)w, box = NULL, picking = NULL, at = -1;
	conds_drop(&work), conds_drop(&was), free(lines), lines = NULL, nlines = 0;
}
static void no(Widget *w) { ui_close(w->win); }

static void first(void)   /* (the first of its cells' is lit) */
{
	at = -1;
	for (int i = 0; i < work.ncond && at < 0; i++)
		at = touches(&work.cond[i]) ? i : at;
	listed(), shows();
}

void conds_follow(void)   /* (the book's changed: when the rules did too, by undoing or with rows put in, the box starts again from them) */
{
	const Tab *t = box && as_of == book->id && on_slot < book->nslot ? book->tab[on_slot] : NULL;
	int as = t && t->ncond == was.ncond;
	for (int i = 0; as && i < was.ncond; i++)
		as = cond_alike(&t->cond[i], &was.cond[i]) && t->cond[i].nq == was.cond[i].nq && !memcmp(t->cond[i].q, was.cond[i].q, (size_t)was.cond[i].nq * sizeof(Rect));
	if (!t || as)
		return;
	conds_drop(&work), conds_drop(&was), conds_copy(&work, t), conds_copy(&was, t);
	changed = 0, first();
}

static int apply(void)   /* (0: something isn't right) */
{
	Tab *t = on_slot < book->nslot ? book->tab[on_slot] : NULL;
	if (!t || as_of != book->id)
		return 1;
	int bad = 0;
	for (int i = 0; i < work.ncond && !bad; i++) {   /* (one with nothing to go by: that one's lit) */
		const Cond *c = &work.cond[i];
		bad = c->kind <= CF_FORMULA && (!c->f[0] || (c->kind == CF_CELL && c->op <= CO_OUTSIDE && !c->f[1]));
		if (bad && i != at)
			at = i, listed(), shows();
	}
	const Cond *c = lit();
	if (c && c->kind <= CF_FORMULA && !bad) {   /* (as it's typed now) */
		Cond k = cond_copy(c);
		bad = !formula_typed(&k, 0, a_e->text) || (!b_e->hidden && !formula_typed(&k, 1, b_e->text));
		cond_free(&k);
	}
	if (bad) {
		ui_message(_("Conditional Formatting"), _("The formula has something that isn't right."));
		return 0;
	}
	if (!changed)
		return 1;
	edit_begin(book, _("Conditional Formatting"));
	edit_conds(book, on_slot);
	conds_drop(t), conds_copy(t, &work);
	edit_end(book);
	changed = 0, conds_drop(&was), conds_copy(&was, t);
	refresh();
	return 1;
}
static void put_on(Widget *w) { (void)w, apply(); }
static void done(Widget *w)
{
	(void)w;
	if (apply())
		ui_close(box), win->focus = grid;
}

void cond_box(void)
{
	if (!edit_commit())
		return;
	if (box)
		ui_close(box);
	const char *names[LEN(kinds)];
	const struct { Widget **w; const char *t; void (*f)(Widget *); } side[] = {{NULL, _("Add"), add}, {&del_b, _("Delete"), drop}, {&up_b, _("Up"), moves}, {&down_b, _("Down"), moves}};
	conds_copy(&work, cur()), conds_copy(&was, cur()), on_slot = book->active, as_of = book->id, sel = chosen(), at = -1, changed = 0;
	if (!(box = ui_window(_("Conditional Formatting"), W, H, 1)))
		return;
	box->on_destroy = gone, box->on_overlay = overlay;
	ui_window_icon_named(box, "deskpad-sheet");
	ui_add(box, UI_LABEL, 12, 12, W - 24, 16, _("The rules on the cells chosen. Those above come first:"));
	list = ui_add(box, UI_LIST, 12, 30, LIST_W, 112, "");
	list->view = UI_VIEW_PLAIN, list->on_change = chosen_line;
	for (int i = 0; i < LEN(side); i++) {
		Widget *b = ui_add(box, UI_BUTTON, LIST_W + 22, 30 + i * 28, W - LIST_W - 34, 23, side[i].t);
		b->on_change = side[i].f;
		if (side[i].w)
			*side[i].w = b;
	}
	all_c = ui_add(box, UI_CHECK, 12, 148, LIST_W, 18, _("All of this sheet's rules"));
	all_c->on_change = all_changed;
	int y = 178, lw = ui_text_w(_("Cells:"), 0), l2 = ui_text_w(_("Goes by:"), 0);
	lw = (l2 > lw ? l2 : lw) + 10;
	ui_add(box, UI_LABEL, 12, y + 3, lw, 16, _("Cells:"));
	places_e = ui_add(box, UI_EDIT, 12 + lw, y, W - 24 - lw, 21, "");
	places_e->on_change = places_changed;
	ui_add(box, UI_LABEL, 12, y + 32, lw, 16, _("Goes by:"));
	kind_c = ui_add(box, UI_COMBO, 12 + lw, y + 29, 250, 21, "");
	for (int i = 0; i < LEN(kinds); i++)
		names[i] = _(kinds[i]);
	ui_set_items(kind_c, names, LEN(kinds));
	y += 58;
	op_c = ui_add(box, UI_COMBO, 12, y, 226, 21, "");
	a_e = ui_add(box, UI_EDIT, 246, y, 130, 21, "");
	int aw = ui_text_w(_("and"), 0);
	and_l = ui_add(box, UI_LABEL, 382, y + 3, aw + 2, 16, _("and"));
	b_e = ui_add(box, UI_EDIT, 390 + aw, y, W - 12 - 390 - aw, 21, "");
	pct_c = ui_add(box, UI_CHECK, 316, y + 2, W - 328, 18, _("Per cent of them"));
	kind_c->on_change = op_c->on_change = a_e->on_change = b_e->on_change = pct_c->on_change = rule_changed;
	/* how they look then */
	y += 32;
	const char *const fl[] = {_("Bold"), _("Italic"), _("Underline"), _("Strikethrough")};
	for (int i = 0; i < 4; i++)
		flag_c[i] = ui_add(box, UI_CHECK, 12 + (i & 1) * 130, y + i / 2 * 22, 126, 18, fl[i]), flag_c[i]->on_change = flag_changed;
	int fw = ui_text_w(_("Fill:"), 0), iw = ui_text_w(_("Letters:"), 0);
	fw = (iw > fw ? iw : fw) + 8;
	fill_l = ui_add(box, UI_LABEL, 280, y + 3, fw, 16, _("Fill:")), fill_b = ui_add(box, UI_CUSTOM, 280 + fw, y, 44, 23, "");
	ink_l = ui_add(box, UI_LABEL, 280, y + 31, fw, 16, _("Letters:")), ink_b = ui_add(box, UI_CUSTOM, 280 + fw, y + 28, 44, 23, "");
	see = ui_add(box, UI_CUSTOM, 280 + fw + 58, y, W - 12 - 338 - fw, 51, "");
	see->draw = see_draw;
	stop_c = ui_add(box, UI_CHECK, 12, y + 64, W - 24, 18, _("Where it's so, the rules below it don't count"));
	/* a scale's colours, a bar's; icons */
	const char *const ends[] = {_("Lowest:"), _("Middle:"), _("Highest:")};
	for (int i = 0, x = 12; i < 3; i++) {
		int w = ui_text_w(ends[i], 0) + 8, wide = !i && ui_text_w(_("Color:"), 0) + 8 > w ? ui_text_w(_("Color:"), 0) + 8 : w;
		col_l[i] = ui_add(box, UI_LABEL, x, y + 3, wide, 16, ends[i]), col_b[i] = ui_add(box, UI_CUSTOM, x + wide, y, 44, 23, "");
		x += wide + 64;
	}
	Widget *const sw[] = {fill_b, ink_b, col_b[0], col_b[1], col_b[2]};
	for (int i = 0; i < 5; i++)
		sw[i]->draw = swatch_draw, sw[i]->event = swatch_event;
	sets = ui_add(box, UI_CUSTOM, 12, y, 3 * SET_W + 8, 7 * SET_H + 6, "");
	sets->draw = sets_draw, sets->event = sets_event;
	hide_c = ui_add(box, UI_CHECK, 12, 396, W / 2 + 40, 18, _("Without the values themselves"));
	back_c = ui_add(box, UI_CHECK, W / 2 + 60, 396, W / 2 - 72, 18, _("The other way round"));
	hide_c->on_change = back_c->on_change = stop_c->on_change = rule_changed;
	const struct { const char *t; void (*f)(Widget *); } bt[] = {{_("OK"), done}, {_("Cancel"), no}, {_("Apply"), put_on}};
	for (int i = 0; i < 3; i++) {
		Widget *b = ui_add(box, UI_BUTTON, W - 12 - 75 - (2 - i) * 81, H - 35, 75, 23, bt[i].t);
		b->on_change = bt[i].f, b->is_default = !i, b->is_cancel = i == 1;
	}
	first();
	XSetTransientForHint(ui_display(), box->xwin, win->xwin);
	ui_show(box);
}

void conds_closed(void)
{
	if (box)
		ui_close(box);
}
