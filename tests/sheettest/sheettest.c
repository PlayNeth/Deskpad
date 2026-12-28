/* Sheet's book worked by a script (sheettest.sh's), a command a line, its words parted by | (what's typed is as a person
   in the locale types it):
     put PLACE TEXT      each cell of the place given what's typed there ('text, =formula, a number, a date)
     is PLACE TEXT       what the cell shows. Another thing: a problem, printed
     has PLACE TEXT      its formula, as it's written
     eval FORMULA TEXT   what a formula comes to
     fmt CODE NUMBER TEXT, look PLACE CODE, rows/cols AT MANY, name NAME PLACE [SHEET], move PLACE ROWS COLS,
     merge PLACE, unmerge PLACE, rejoin PLACE (instead of those in it),
     joined PLACE yes, end AT MANY 1 (rows put in there would push something off), print PLACE and printed PLACE (its area), sheet NAME, copy NAME NEW, go NAME, drop NAME,
     old PLACE yes|reads|no (its value's out of date: its own, what it reads), recalc, undo, lost shapes, or looks (an .xlsx loses them; lost looks ods: an .ods), fill PLACE COLOR,
     shade PLACE TEXT (its fill's colours: an angle, or a box, and where each is; none), paint PLACE W H X Y COLOR (the pixel there, that large), save FILE, load FILE, no FILE (it mustn't open) */
#include "files.h"
#include "i18n.h"
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* (what only the pictures' part has) */
const char *metafile_kind(const void *data, size_t n) { return (void)data, (void)n, NULL; }
int metafile_size(const void *data, size_t n, int *w, int *h) { return (void)data, (void)n, (void)w, (void)h, 0; }

static Book *b;
static int line, bad;

static void same(const char *what, const char *got, const char *want)
{
	if (strcmp(got, want))
		printf("line %d: %s is <%s>, not <%s>\n", line, what, got, want), bad = 1;
}

static int place(const char *s, int *slot, Rect *q)
{
	if (place_parse(b, s, GC(b->active, 0), D_LOCAL, slot, q))
		return 1;
	printf("line %d: no such place as %s\n", line, s), bad = 1;
	return 0;
}

static const char *shown(int gc, int r)
{
	static char s[2000];
	Cell k = book_get(b, gc, r);
	fmt_value(b, k.v, b->fmt[b->style[k.st].fmt], s, sizeof s, NULL);
	return s;
}

static int typed(int gc, int r, const char *t)
{
	Cell k = {{0}, 0, 0};
	Val v;
	char f[80] = "";
	if (*t == '=') {
		int64_t g = formula_compile(b, t + 1, r, gc, D_LOCAL);
		if (g < 0)
			return printf("line %d: %s isn't a formula\n", line, t), bad = 1, 0;
		k.f = (uint32_t)g + 1;
	} else if (*t == '\'')
		k.v = val_str(b, t + 1, strlen(t + 1));
	else if (parse_typed(b, t, &v, f, sizeof f)) {
		k.v = v;
		if (*f)
			k.st = book_style(b, &(Style){.fmt = book_fmt(b, f)});
	} else
		k.v = val_str(b, t, strlen(t));
	edit_cell(b, gc, r, k);
	return 1;
}

static int kind_of(const char *path)
{
	const char *e = strrchr(path, '.');
	return !strcmp(e, ".ods") ? FILE_ODS : !strcmp(e, ".csv") ? FILE_CSV : FILE_XLSX;
}

static void run(char **w, int n)
{
	const char *c = w[0], *x = n > 1 ? w[1] : "", *y = n > 2 ? w[2] : "", *z = n > 3 ? w[3] : "";
	int slot, kind;
	Rect q;
	if (!strcmp(c, "put") && place(x, &slot, &q)) {
		edit_begin(b, "put");
		for (int r = q.r0; r <= q.r1; r++)
			for (int k = q.c0; k <= q.c1 && typed(GC(slot, k), r, y); k++)
				;
		edit_end(b);
	} else if (!strcmp(c, "is") && place(x, &slot, &q))
		same(x, shown(GC(slot, q.c0), q.r0), y);
	else if (!strcmp(c, "has") && place(x, &slot, &q)) {
		Cell k = book_get(b, GC(slot, q.c0), q.r0);
		char *t = k.f ? formula_text(b, k.f - 1, q.r0, GC(slot, q.c0), D_LOCAL) : strdup("");
		same(x, t, y), free(t);
	} else if (!strcmp(c, "old") && place(x, &slot, &q))
		same(x, (const char *[]){"no", "yes", "reads"}[book_old(b, GC(slot, q.c0), q.r0)], y);
	else if (!strcmp(c, "eval")) {
		edit_begin(b, "eval");
		edit_cell(b, GC(b->active, 50), 60, (Cell){{0}, 0, 0});
		typed(GC(b->active, 50), 60, x);
		edit_end(b);
		same(x, shown(GC(b->active, 50), 60), y);
	} else if (!strcmp(c, "fmt")) {
		char s[400];
		if (*y == '\'')
			fmt_value(b, val_str(b, y + 1, strlen(y + 1)), x, s, sizeof s, NULL);
		else {
			char *old = strdup(setlocale(LC_NUMERIC, NULL));
			setlocale(LC_NUMERIC, "C");
			double d = strtod(y, NULL);
			setlocale(LC_NUMERIC, old), free(old);
			fmt_value(b, val_num(d), x, s, sizeof s, NULL);
		}
		same(x, s, z);
	} else if (!strcmp(c, "look") && place(x, &slot, &q)) {
		edit_begin(b, "look");
		edit_style(b, GC(slot, q.c0), q.r0, book_style(b, &(Style){.fmt = book_fmt(b, y)}));
		edit_end(b);
	} else if (!strcmp(c, "rows") || !strcmp(c, "cols"))
		edit_begin(b, "in"), edit_insert(b, b->active, *c == 'r', atoi(x) - 1, atoi(y)), edit_end(b);
	else if (!strcmp(c, "name")) {
		b->name = realloc(b->name, (size_t)(b->nname + 1) * sizeof *b->name);
		memset(&b->name[b->nname], 0, sizeof *b->name);
		b->name[b->nname].name = strdup(x), b->name[b->nname].def = strdup(y);
		b->name[b->nname++].tab = *z ? book_find_tab(b, z, strlen(z)) : -1;
	} else if (!strcmp(c, "move") && place(x, &slot, &q))
		edit_begin(b, "move"), places_moved(b, slot, q, atoi(y), atoi(z), slot), edit_end(b);
	else if (!strcmp(c, "named")) {
		int i = 0;
		while (i < b->nname && strcmp(b->name[i].name, x))
			i++;
		same(x, i < b->nname ? b->name[i].def : "gone", y);
	} else if (!strcmp(c, "merge") && place(x, &slot, &q)) {
		Tab *t = b->tab[slot];
		t->merge = realloc(t->merge, sizeof q * (size_t)(t->nmerge + 1));
		t->merge[t->nmerge++] = q;
	} else if (!strcmp(c, "unmerge") && place(x, &slot, &q))
		edit_begin(b, "apart"), edit_merges(b, slot, q, NULL, 0), edit_end(b);
	else if (!strcmp(c, "rejoin") && place(x, &slot, &q))
		edit_begin(b, "joined"), edit_merges(b, slot, q, &q, 1), edit_end(b);
	else if (!strcmp(c, "joined") && place(x, &slot, &q)) {
		int in = 0;
		for (int i = 0; i < b->tab[slot]->nmerge; i++)
			in += !memcmp(&b->tab[slot]->merge[i], &q, sizeof q);
		same(x, in ? "yes" : "no", y);
	} else if (!strcmp(c, "end"))
		same(x, over_end(b, b->active, 1, atoi(x) - 1, atoi(y)) ? "1" : "0", z);
	else if (!strcmp(c, "print") && place(x, &slot, &q))
		b->tab[slot]->page.area = q, b->tab[slot]->page.r0 = b->tab[slot]->page.r1 = q.r0;
	else if (!strcmp(c, "printed") && place(x, &slot, &q)) {
		const Page *p = &b->tab[slot]->page;
		if (memcmp(&p->area, &q, sizeof q) || p->r0 != q.r0 || p->r1 != q.r0)
			printf("line %d: %s isn't what's printed\n", line, x), bad = 1;
	} else if (!strcmp(c, "sheet"))
		edit_begin(b, "sheet"), b->active = edit_add_tab(b, x, -1, -1), edit_end(b);
	else if (!strcmp(c, "copy"))
		edit_begin(b, "copy"), edit_add_tab(b, y, -1, book_find_tab(b, x, strlen(x))), edit_end(b);
	else if (!strcmp(c, "go"))
		b->active = book_find_tab(b, x, strlen(x));
	else if (!strcmp(c, "drop"))
		edit_begin(b, "drop"), edit_remove_tab(b, book_find_tab(b, x, strlen(x))), edit_end(b), b->active = b->order[0];
	else if (!strcmp(c, "recalc"))
		book_recalc_all(b);
	else if (!strcmp(c, "lost"))
		same("what's lost", file_loses(b, kind_of(*y ? ".ods" : ".xlsx")) & LOST_SHAPE ? "shapes" : file_loses(b, kind_of(*y ? ".ods" : ".xlsx")) & LOSE_LOOK ? "looks" : "", x);
	else if (!strcmp(c, "shade") && place(x, &slot, &q)) {
		const Style *f = &b->style[book_get(b, GC(slot, q.c0), q.r0).st];
		const Grad *g = style_grad(b, f);
		char s[300] = "none";
		int n = !g ? 0 : g->path ? snprintf(s, sizeof s, "%g,%g,%g,%g", g->box[B_LEFT], g->box[B_TOP], g->box[B_RIGHT], g->box[B_BOTTOM]) : snprintf(s, sizeof s, "%g", g->turn);
		for (int i = 0; g && i < g->n && n < 250; i++)
			n += snprintf(s + n, sizeof s - (size_t)n, " %g:%06x", g->stop[i].at, g->stop[i].rgb);
		if (g)
			snprintf(s + n, sizeof s - (size_t)n, " (%06x)", f->fill);
		same(x, s, y);
	} else if (!strcmp(c, "paint") && place(x, &slot, &q)) {
		const Grad *g = style_grad(b, &b->style[book_get(b, GC(slot, q.c0), q.r0).st]);
		int w = 0, h = 0, at = 0, down = 0;
		char is[8] = "", want[8] = "";
		uint32_t px = 0;
		if (sscanf(y, "%d %d %d %d %7s", &w, &h, &at, &down, want) == 5 && g)
			grad_paint(g, w, h, at, down, 1, 1, &px), snprintf(is, sizeof is, "%06x", px & 0xffffff);
		same(x, is, want);
	}
	else if (!strcmp(c, "fill") && place(x, &slot, &q)) {
		Style s = b->style[book_get(b, GC(slot, q.c0), q.r0).st];
		s.fill = (uint32_t)strtoul(y, NULL, 16), s.flags |= S_FILL;
		edit_begin(b, "fill"), edit_style(b, GC(slot, q.c0), q.r0, book_style(b, &s)), edit_end(b);
	}
	else if (!strcmp(c, "undo"))
		book_undo(b, 0, &slot, &q);
	else if (!strcmp(c, "save")) {
		if (file_save(b, x, kind_of(x)) != 0)
			printf("line %d: %s couldn't be saved\n", line, x), bad = 1;
	} else if (!strcmp(c, "load") || !strcmp(c, "no")) {
		Book *o = file_load(x, &kind);
		if (!o != (*c == 'n'))
			printf("line %d: %s was %sopened\n", line, x, o ? "" : "not "), bad = 1;
		if (o)
			book_free(b), b = o;
	} else if (!strcmp(c, "new"))
		book_free(b), b = book_new(), book_add_tab(b, "S1", -1);
}

int main(void)
{
	char s[4000];
	i18n_init();
	setlocale(LC_ALL, "");
	b = book_new();
	book_add_tab(b, "S1", -1);
	while (fgets(s, sizeof s, stdin)) {   /* (^M in it: a carriage return) */
		char *w[6], *p = s;
		int n = 0;
		line++;
		s[strcspn(s, "\n")] = 0;
		if (!*s || *s == '#')
			continue;
		for (char *q = s; (q = strstr(q, "^M"));)
			*q++ = '\r', memmove(q, q + 1, strlen(q));
		while (n < 6 && (w[n] = strsep(&p, "|")))
			n++;
		run(w, n);
	}
	book_free(b);
	return bad;
}
