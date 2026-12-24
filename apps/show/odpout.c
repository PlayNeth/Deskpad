/* OpenDocument's presentations, written (.odp): the slides first, into memory, their styles gathered as they come up. */
#include "../../common/i18n.h"
#include "../../common/version.h"
#include "../works/plotfile.h"
#include "deckfile.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct { char *key; char name[16]; } Made;
typedef struct {
	Deck *d;
	Buf body, *styles;               /* (styles: the slides' own, or the masters') */
	Buf auto_, master_auto, drawn;   /* (drawn: gradients and pictures behind things, which everyone's styles have) */
	Made *made; int nmade, cmade;
	int in_master;
	char *pic;                       /* (which pictures are used) */
	int shades;
	const Shape **chart; int nchart;
} Out;

static void put(Buf *b, const char *s) { buf_add(b, s, strlen(s)); }
static void putf(Buf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void putf(Buf *b, const char *fmt, ...)
{
	char t[2048];
	va_list a;
	va_start(a, fmt);
	int n = vsnprintf(t, sizeof t, fmt, a);
	va_end(a);
	buf_add(b, t, n < 0 ? 0 : (size_t)n < sizeof t ? (size_t)n : sizeof t - 1);
}

static void esc(Buf *b, const char *s, size_t n)
{
	size_t from = 0;
	for (size_t i = 0; i <= n; i++) {
		const char *r = i == n ? "" : s[i] == '&' ? "&amp;" : s[i] == '<' ? "&lt;" : s[i] == '>' ? "&gt;" : s[i] == '"' ? "&quot;" : (unsigned char)s[i] < 32 && s[i] != '\t' && s[i] != '\n' ? "" : NULL;
		if (!r)
			continue;
		buf_add(b, s + from, i - from), put(b, r), from = i + 1;
	}
}

/* a style by all it says: one like it that's there already, or a new one; its name */
static const char *style(Out *o, const char *kind, const char *family, const char *more, const char *inside)
{
	Buf k = {0};
	putf(&k, "%d|%s|%s|", o->in_master, family, more), put(&k, inside);
	for (int i = 0; i < o->nmade; i++)
		if (!strcmp(o->made[i].key, k.p)) {
			free(k.p);
			return o->made[i].name;
		}
	if (o->nmade == o->cmade && !(o->made = realloc(o->made, (size_t)(o->cmade = o->cmade ? o->cmade * 2 : 128) * sizeof *o->made)))
		abort();
	Made *m = &o->made[o->nmade++];
	m->key = k.p;
	snprintf(m->name, sizeof m->name, "%s%s%d", o->in_master ? "M" : "", kind, o->nmade);
	if (!strcmp(family, "list"))
		putf(o->styles, "<text:list-style style:name=\"%s\">", m->name), put(o->styles, inside), put(o->styles, "</text:list-style>");
	else
		putf(o->styles, "<style:style style:name=\"%s\" style:family=\"%s\"%s>", m->name, family, more), put(o->styles, inside), put(o->styles, "</style:style>");
	return m->name;
}

#define CM(v) ((v) / 72 * 2.54)

/* ---- paint ---- */

static void paint(Out *o, Buf *b, const Paint *f)
{
	switch (f->kind) {
	case PAINT_NONE: put(b, " draw:fill=\"none\""); break;
	case PAINT_SOLID: putf(b, " draw:fill=\"solid\" draw:fill-color=\"#%06x\"", f->c & 0xffffff); break;
	case PAINT_PIC:
		o->pic[f->pic] = 1;
		putf(b, " draw:fill=\"bitmap\" draw:fill-image-name=\"Picture%d\" style:repeat=\"stretch\"", f->pic);
		putf(&o->drawn, "<draw:fill-image draw:name=\"Picture%d\" xlink:href=\"Pictures/%d.%s\" xlink:type=\"simple\" xlink:show=\"embed\" xlink:actuate=\"onLoad\"/>", f->pic, f->pic, o->d->pool->pic[f->pic - 1].kind);
		break;
	default: {
		int n = ++o->shades, round = f->kind == PAINT_ROUND, z = f->nstop - 1;
		putf(b, " draw:fill=\"gradient\" draw:fill-gradient-name=\"Shade%d\"", n);
		putf(&o->drawn, "<draw:gradient draw:name=\"Shade%d\" draw:style=\"%s\" draw:start-color=\"#%06x\" draw:end-color=\"#%06x\" draw:start-intensity=\"100%%\" draw:end-intensity=\"100%%\" draw:angle=\"%ddeg\" draw:border=\"0%%\"%s>", n, round ? "rectangular" : "linear",
		     f->stop[round ? z : 0].c, f->stop[round ? 0 : z].c, round ? 0 : ((90 - f->angle) % 360 + 360) % 360, round ? " draw:cx=\"50%\" draw:cy=\"50%\"" : "");
		for (int i = 0; i < f->nstop; i++) {
			int k = round ? z - i : i;
			putf(&o->drawn, "<loext:gradient-stop svg:offset=\"%.2f\" loext:color-type=\"rgb\" loext:color-value=\"#%06x\"/>", (round ? 100 - f->stop[k].at : f->stop[k].at) / 100.0, f->stop[k].c);
		}
		put(&o->drawn, "</draw:gradient>");
	}
	}
	if (f->clear && f->kind)
		putf(b, " draw:opacity=\"%d%%\"", 100 - f->clear);
}

/* ---- text ---- */

static void look(Buf *b, const Look *l)
{
	put(b, "<style:text-properties fo:font-family=\"'"), esc(b, l->font, strlen(l->font));
	putf(b, "'\" fo:font-size=\"%gpt\" fo:color=\"#%06x\" fo:font-weight=\"%s\" fo:font-style=\"%s\"", l->size / 2.0, (l->color == AUTO_COLOR ? 0 : l->color) & 0xffffff, l->flags & L_BOLD ? "bold" : "normal", l->flags & L_ITALIC ? "italic" : "normal");
	putf(b, " style:text-underline-style=\"%s\"%s", l->flags & L_UNDER ? "solid" : "none", l->flags & L_UNDER ? " style:text-underline-width=\"auto\" style:text-underline-color=\"font-color\"" : "");
	putf(b, " style:text-line-through-style=\"%s\"", l->flags & L_STRIKE ? "solid" : "none");
	if (l->flags & (L_SUP | L_SUB))
		putf(b, " style:text-position=\"%s 62%%\"", l->flags & L_SUP ? "33%" : "-14%");
	if (l->flags & L_CAPS)
		put(b, " fo:text-transform=\"uppercase\"");
	if (l->flags & L_SMALL)
		put(b, " fo:font-variant=\"small-caps\"");
	if (l->back != AUTO_COLOR)
		putf(b, " fo:background-color=\"#%06x\"", l->back);
	/* (Asian and Arabic letters: the same size and weight) */
	putf(b, " style:font-size-asian=\"%gpt\" style:font-size-complex=\"%gpt\" style:font-weight-asian=\"%s\" style:font-weight-complex=\"%s\"/>", l->size / 2.0, l->size / 2.0, l->flags & L_BOLD ? "bold" : "normal", l->flags & L_BOLD ? "bold" : "normal");
}

static void setting(Buf *b, const Set *s)
{
	static const char *const al[] = {"left", "center", "right", "justify"}, *const from_right[] = {"right", "center", "left", "justify"}, *const tk[] = {"left", "center", "right", "char"};
	putf(b, "<style:paragraph-properties fo:margin-left=\"%.4fcm\" fo:margin-right=\"%.4fcm\" fo:text-indent=\"%.4fcm\" fo:margin-top=\"%.4fcm\" fo:margin-bottom=\"%.4fcm\" fo:text-align=\"%s\" style:writing-mode=\"%s\"", s->list ? 0 : CM(s->left / 20.0), CM(s->right / 20.0), s->list ? 0 : CM(s->first / 20.0),
	     CM(s->before / 20.0), CM(s->after / 20.0), s->rtl ? from_right[s->align & 3] : al[s->align & 3], s->rtl ? "rl-tb" : "lr-tb");
	if (s->spacing == SP_TIMES)
		putf(b, " fo:line-height=\"%ld%%\"", lround(s->line / 2.4));
	else
		putf(b, " %s=\"%.4fcm\"", s->spacing == SP_EXACT ? "fo:line-height" : "style:line-height-at-least", CM(s->line / 20.0));
	if (!s->ntab) {
		put(b, "/>");
		return;
	}
	put(b, "><style:tab-stops>");
	for (int i = 0; i < s->ntab; i++)
		putf(b, "<style:tab-stop style:position=\"%.4fcm\" style:type=\"%s\"%s/>", CM(s->tab[i].at / 20.0), tk[s->tab[i].kind & 3], s->tab[i].kind == TAB_DECIMAL ? " style:char=\".\"" : "");
	put(b, "</style:tab-stops></style:paragraph-properties>");
}

/* a list's levels, as those paragraphs that are in it are set (left and first: twips; -1 where none is) */
static void levels(Buf *b, const List *l, const int *left, const int *first)
{
	static const char *const nf[] = {"", "1", "a", "A", "i", "I"};
	for (int i = 0; i < 9; i++) {
		const ListLevel *v = &l->lv[i];
		int L = left[i] >= 0 ? left[i] : 450 + i * 540, F = left[i] >= 0 ? first[i] : -450, wide = F < 0 ? -F : 0, before = L - wide;
		if (v->kind == N_BULLET)
			putf(b, "<text:list-level-style-bullet text:level=\"%d\" text:bullet-char=\"", i + 1), esc(b, v->text, strlen(v->text)), put(b, "\">");
		else {
			size_t n = strlen(v->text);
			putf(b, "<text:list-level-style-number text:level=\"%d\" style:num-format=\"%s\" style:num-suffix=\"", i + 1, v->kind <= N_BIG_ROMAN ? nf[v->kind] : "");
			if (n && (v->text[n - 1] == '.' || v->text[n - 1] == ')'))
				buf_add(b, v->text + n - 1, 1);
			putf(b, "\" text:start-value=\"%d\">", v->from > 0 ? v->from : 1);
		}
		putf(b, "<style:list-level-properties text:space-before=\"%.4fcm\" text:min-label-width=\"%.4fcm\"/>", CM(before / 20.0), CM(wide / 20.0));
		put(b, v->kind == N_BULLET ? "<style:text-properties style:use-window-font-color=\"false\" fo:font-size=\"100%\"/></text:list-level-style-bullet>" : "<style:text-properties fo:font-size=\"100%\"/></text:list-level-style-number>");
	}
}

/* an address as OpenDocument has it: another slide by its name; 0: to one that isn't there any more */
static int link_out(const Out *o, uint32_t word, char *out, size_t n)
{
	const char *to = word ? o->d->pool->word[word] : "";
	int page = strncmp(to, "#slide-", 7) ? -1 : link_goes(o->d, to, 0);
	if (page >= 0)
		snprintf(out, n, "#page%d", page + 1);
	else
		snprintf(out, n, "%s", to);
	for (int i = 0; i < JUMPS; i++)
		if (!strcmp(to, jumps[i].to))
			snprintf(out, n, "#action?jump=%s", jumps[i].pptx);
	return *to && (page >= 0 || strncmp(to, "#slide-", 7));
}

static void words(Out *o, const Para *p)
{
	const Doc *d = o->d->pool;
	Buf *b = &o->body;
	for (int r = 0, a = 0; r < p->nrun; a = p->run[r++].end) {
		const Look *l = &d->look[p->run[r].look];
		Buf t = {0};
		look(&t, l);
		char to[1200];
		int leads = link_out(o, l->link, to, sizeof to);
		putf(b, "<text:span text:style-name=\"%s\">", style(o, "T", "text", "", t.p));
		if (leads)   /* (within the letters' looks: LibreOffice drops the words when it's round them) */
			put(b, "<text:a xlink:type=\"simple\" xlink:href=\""), esc(b, to, strlen(to)), put(b, "\">");
		free(t.p);
		for (int i = a; i < p->run[r].end;) {
			if (l->field && !strncmp(p->t + i, OBJECT, 3)) {
				static const char *const f[FIELD_KINDS] = {"", "page-number", "page-count", "date", "time", "file-name", "title"};
				char s[128];
				field_text(d, l->field, 0, s, sizeof s);
				putf(b, "<text:%s%s>", f[l->field], l->field == FIELD_DATE || l->field == FIELD_TIME ? " text:fixed=\"false\"" : ""), esc(b, l->field == FIELD_PAGE ? "<number>" : s, strlen(l->field == FIELD_PAGE ? "<number>" : s)), putf(b, "</text:%s>", f[l->field]);
				i += 3;
			} else if (p->t[i] == '\n')
				put(b, "<text:line-break/>"), i++;
			else if (p->t[i] == '\t')
				put(b, "<text:tab/>"), i++;
			else if (p->t[i] == ' ' && (!i || p->t[i - 1] == ' ' || i + 1 == p->n)) {
				int n = 0;
				while (i < p->run[r].end && p->t[i] == ' ')
					i++, n++;
				putf(b, "<text:s text:c=\"%d\"/>", n);
			} else {
				int k = i + 1;
				while (k < p->run[r].end && p->t[k] != '\n' && p->t[k] != '\t' && !(p->t[k] == ' ' && (p->t[k - 1] == ' ' || k + 1 == p->n)) && !(l->field && !strncmp(p->t + k, OBJECT, 3)))
					k++;
				esc(b, p->t + i, (size_t)(k - i)), i = k;
			}
		}
		put(b, leads ? "</text:a></text:span>" : "</text:span>");
	}
}

static void paragraphs(Out *o, const Text *t, int a, int z)
{
	const Doc *d = o->d->pool;
	Buf *b = &o->body;
	int open = 0, list = 0;   /* (how deep in lists we are, and whose) */
	for (int i = a; i < z; i++) {
		const Para *p = &t->p[i];
		const Set *s = &d->set[p->set];
		int want = s->list ? s->level + 1 : 0;
		if (list != s->list || want == 0) {
			while (open > 0)
				put(b, "</text:list-item></text:list>"), open--;
			list = s->list;
		}
		if (want) {
			if (!open) {   /* (its style: from all of those in a row) */
				int left[9], first[9];
				Buf l = {0};
				for (int k = 0; k < 9; k++)
					left[k] = -1, first[k] = 0;
				for (int k = i; k < z && d->set[t->p[k].set].list == s->list; k++) {
					const Set *q = &d->set[t->p[k].set];
					if (left[q->level] < 0)
						left[q->level] = q->left < 0 ? 0 : q->left, first[q->level] = q->first;
				}
				levels(&l, &d->list[s->list - 1], left, first);
				putf(b, "<text:list text:style-name=\"%s\"><text:list-item>", style(o, "L", "list", "", l.p)), open = 1;
				free(l.p);
			} else if (want <= open) {
				while (open > want)
					put(b, "</text:list-item></text:list>"), open--;
				put(b, "</text:list-item><text:list-item>");
			}
			while (open < want)
				put(b, "<text:list><text:list-item>"), open++;
		}
		Buf k = {0};
		setting(&k, s), look(&k, &d->look[p->nrun ? p->run[p->nrun - 1].look : p->look]);
		putf(b, "<text:p text:style-name=\"%s\">", style(o, "P", "paragraph", "", k.p));
		free(k.p);
		words(o, p), put(b, "</text:p>");
	}
	while (open-- > 0)
		put(b, "</text:list-item></text:list>");
}

/* ---- shapes ---- */

static void place(Out *o, const Shape *s)
{
	Buf *b = &o->body;
	putf(b, " svg:width=\"%.4fcm\" svg:height=\"%.4fcm\"", CM(s->w), CM(s->h));
	if (fabs(s->turn) < 0.001) {
		putf(b, " svg:x=\"%.4fcm\" svg:y=\"%.4fcm\"", CM(s->x), CM(s->y));
		return;
	}
	double a = -s->turn * M_PI / 180, cx = s->w / 2, cy = s->h / 2, rx = cx * cos(a) + cy * sin(a), ry = -cx * sin(a) + cy * cos(a);
	putf(b, " draw:transform=\"rotate (%.9f) translate (%.4fcm %.4fcm)\"", a, CM(s->x + cx - rx), CM(s->y + cy - ry));
}

static const char *const tips[] = {"", "Arrow", "Line_20_Arrow", "Circle", "Diamond"};

static const char *graphic(Out *o, const Shape *s, const char *parent)
{
	static const char *const va[] = {"top", "middle", "bottom"};
	Buf g = {0};
	char more[160];
	put(&g, "<style:graphic-properties"), paint(o, &g, s->kind == SH_LINE || s->kind == SH_PIC ? &(Paint){0} : &s->fill);
	if (s->line == AUTO_COLOR)
		put(&g, " draw:stroke=\"none\"");
	else
		putf(&g, " draw:stroke=\"%s\"%s svg:stroke-color=\"#%06x\" svg:stroke-width=\"%.4fcm\"", s->dash ? "dash" : "solid", s->dash == 2 ? " draw:stroke-dash=\"Dots\"" : s->dash ? " draw:stroke-dash=\"Dashes\"" : "", s->line & 0xffffff, CM(s->line_w));
	double tw = fmax(s->line_w * 3, 5);
	if (s->kind == SH_LINE) {
		if (s->tip0)
			putf(&g, " draw:marker-start=\"%s\" draw:marker-start-width=\"%.4fcm\"", tips[s->tip0 > 4 ? 1 : s->tip0], CM(tw));
		if (s->tip1)
			putf(&g, " draw:marker-end=\"%s\" draw:marker-end-width=\"%.4fcm\"", tips[s->tip1 > 4 ? 1 : s->tip1], CM(tw));
	}
	if (s->shadow)
		put(&g, " draw:shadow=\"visible\" draw:shadow-offset-x=\"0.106cm\" draw:shadow-offset-y=\"0.106cm\" draw:shadow-color=\"#000000\" draw:shadow-opacity=\"35%\"");
	if (s->kind == SH_PIC && (s->crop[0] != 0 || s->crop[1] != 0 || s->crop[2] != 0 || s->crop[3] != 0) && s->pic) {
		const Pic *p = &o->d->pool->pic[s->pic - 1];
		double w = p->w * 0.75, h = p->h * 0.75;   /* (at a picture's own size: 96 to the inch) */
		putf(&g, " fo:clip=\"rect(%.4fcm, %.4fcm, %.4fcm, %.4fcm)\"", CM(s->crop[1] * h), CM(s->crop[2] * w), CM(s->crop[3] * h), CM(s->crop[0] * w));
	}
	if (s->kind == SH_PIC && (s->flipx || s->flipy))
		putf(&g, " style:mirror=\"%s\"", s->flipx && s->flipy ? "vertical horizontal" : s->flipx ? "horizontal" : "vertical");
	if (s->kind == SH_SHAPE) {
		putf(&g, " fo:padding-left=\"%.4fcm\" fo:padding-top=\"%.4fcm\" fo:padding-right=\"%.4fcm\" fo:padding-bottom=\"%.4fcm\" draw:textarea-vertical-align=\"%s\"", CM(s->in[0]), CM(s->in[1]), CM(s->in[2]), CM(s->in[3]), va[s->valign > 2 ? 0 : s->valign]);
		putf(&g, " draw:auto-grow-height=\"%s\" draw:fit-to-size=\"%s\" fo:wrap-option=\"%s\"", s->fit == FIT_GROW ? "true" : "false", s->fit == FIT_SHRINK ? "shrink-to-fit" : "false", s->wrap ? "wrap" : "no-wrap");
		if (!s->wrap)
			putf(&g, " draw:auto-grow-width=\"%s\"", s->fit == FIT_GROW ? "true" : "false");
	}
	put(&g, "/>");
	snprintf(more, sizeof more, " style:parent-style-name=\"%s\"", parent);
	const char *n = style(o, "gr", s->hold && s->hold <= HOLD_BODY ? "presentation" : "graphic", more, g.p);
	free(g.p);
	return n;
}

static void named(Buf *b, const Shape *s)
{
	if (*s->name)
		put(b, " draw:name=\""), esc(b, s->name, strlen(s->name)), put(b, "\"");
}

static void said(Out *o, const Shape *s)   /* (what a click on it does; what it shows, in words) */
{
	Buf *b = &o->body;
	char to[1200];
	const char *act = NULL;
	for (int i = 0; s->link && i < JUMPS; i++)
		act = strcmp(o->d->pool->word[s->link], jumps[i].to) ? act : jumps[i].odp;
	if (link_out(o, s->link, to, sizeof to)) {
		putf(b, "<office:event-listeners><presentation:event-listener script:event-name=\"dom:click\" presentation:action=\"%s\"", act ? act : "show");
		if (!act)
			put(b, " xlink:href=\""), esc(b, to, strlen(to)), put(b, "\" xlink:type=\"simple\" xlink:show=\"embed\" xlink:actuate=\"onRequest\"");
		put(b, "/></office:event-listeners>");
	}
	if (s->alt)
		put(b, "<svg:desc>"), esc(b, s->alt, strlen(s->alt)), put(b, "</svg:desc>");
}

static void table(Out *o, const Shape *s)
{
	static const char *const va[] = {"top", "middle", "bottom"};
	const Table *t = s->table;
	Buf *b = &o->body;
	double *row = malloc((size_t)t->rows * sizeof *row);
	int i = 0;
	char k[512];
	if (!row)
		abort();
	table_heights(o->d, s, 0, row);
	put(b, "<draw:frame draw:layer=\"layout\""), named(b, s), place(o, s), put(b, "><table:table>");
	for (int c = 0; c < t->cols; c++)
		snprintf(k, sizeof k, "<style:table-column-properties style:column-width=\"%.4fcm\" style:use-optimal-column-width=\"false\"/>", CM(t->width[c] / 20.0)), putf(b, "<table:table-column table:style-name=\"%s\"/>", style(o, "co", "table-column", "", k));
	for (int r = 0; r < t->rows; r++) {
		snprintf(k, sizeof k, "<style:table-row-properties style:row-height=\"%.4fcm\"/>", CM(row[r])), putf(b, "<table:table-row table:style-name=\"%s\">", style(o, "ro", "table-row", "", k));
		for (int c = 0; c < t->cols; c++) {
			const CellLook *l = cell_of(t, r, c);
			if (l->gone) {
				put(b, "<table:covered-table-cell/>");
				continue;
			}
			int n = snprintf(k, sizeof k, "<style:graphic-properties draw:fill=\"%s\"", l->fill == AUTO_COLOR ? "none" : "solid");
			if (l->fill != AUTO_COLOR)
				n += snprintf(k + n, sizeof k - (size_t)n, " draw:fill-color=\"#%06x\"", l->fill);
			n += snprintf(k + n, sizeof k - (size_t)n, " draw:textarea-vertical-align=\"%s\" fo:padding-left=\"%.4fcm\" fo:padding-right=\"%.4fcm\" fo:padding-top=\"0.127cm\" fo:padding-bottom=\"0.127cm\"/><style:paragraph-properties fo:border=\"", va[l->valign > 2 ? 0 : l->valign], CM(t->pad / 20.0), CM(t->pad / 20.0));
			if (t->line)
				snprintf(k + n, sizeof k - (size_t)n, "%.4fpt solid #%06x\"/>", t->line / 8.0, t->color == AUTO_COLOR ? 0 : t->color & 0xffffff);
			else
				snprintf(k + n, sizeof k - (size_t)n, "none\"/>");
			putf(b, "<table:table-cell table:style-name=\"%s\"", style(o, "ce", "table-cell", "", k));
			if (l->across > 1 || l->down > 1)
				putf(b, " table:number-columns-spanned=\"%d\" table:number-rows-spanned=\"%d\"", l->across, l->down);
			put(b, ">");
			int from = i;
			while (i < s->text.n && s->text.p[i].row == r && s->text.p[i].col == c)
				i++;
			paragraphs(o, &s->text, from, i);
			put(b, "</table:table-cell>");
		}
		put(b, "</table:table-row>");
	}
	free(row);
	put(b, "</table:table>"), said(o, s), put(b, "</draw:frame>");
}

static void adjusted(Buf *b, const Shape *s)   /* (where its yellow handles are) */
{
	put(b, " deskpad:adjusted=\"");
	for (int i = 0; i < s->nadj; i++)
		putf(b, "%s%d", i ? " " : "", s->adj[i]);
	put(b, "\"");
}

static void outline(Out *o, const Shape *s)   /* (its geometry: the path itself, for any program) */
{
	Buf *b = &o->body;
	Path g = {0};
	Shape k = *s;
	double r[4];
	k.flipx = k.flipy = 0;
	geom_path(&k, &g), geom_text(&k, r);
	putf(b, "<draw:enhanced-geometry svg:viewBox=\"0 0 %ld %ld\" draw:type=\"", lround(s->w * 100), lround(s->h * 100));
	/* (a name of our own beside it for what it is: under PowerPoint's, LibreOffice puts the text elsewhere) */
	put(b, s->npath ? "non-primitive\"" : !strcmp(s->geom, "rect") ? "rectangle\"" : !strcmp(s->geom, "ellipse") ? "ellipse\"" : "non-primitive\"");
	if (!s->npath)
		put(b, " deskpad:shape=\""), esc(b, s->geom, strlen(s->geom)), put(b, "\"");
	if (s->nadj)
		adjusted(b, s);
	if (s->flipx)
		put(b, " draw:mirror-horizontal=\"true\"");
	if (s->flipy)
		put(b, " draw:mirror-vertical=\"true\"");
	putf(b, " draw:text-areas=\"%ld %ld %ld %ld\" draw:enhanced-path=\"", lround(r[0] * 100), lround(r[1] * 100), lround((r[0] + r[2]) * 100), lround((r[1] + r[3]) * 100));
	for (int i = 0; i < g.nsub; i++) {
		int from = g.sub[i].from, to = i + 1 < g.nsub ? g.sub[i + 1].from : g.n;
		for (int j = from; j < to; j++)
			putf(b, "%s%ld %ld ", j == from ? "M " : j == from + 1 ? "L " : "", lround(g.xy[2 * j] * 100), lround(g.xy[2 * j + 1] * 100));
		if (g.sub[i].closed)
			put(b, "Z ");
		if (i + 1 == g.nsub || g.sub[i + 1].closed != 2)   /* (a hole goes with the one before it) */
			put(b, g.sub[i].closed ? "N " : "F N ");
	}
	put(b, "\"/>");
	free(g.xy);
}

static void shape(Out *o, const Shape *s, const char *master)
{
	static const char *const cls[] = {"", "title", "subtitle", "outline"}, *const up[] = {"standard", "title", "subtitle", "outline1"};
	Buf *b = &o->body;
	char parent[120];
	if (s->kind == SH_TABLE) {
		table(o, s);
		return;
	}
	if (s->kind == SH_CHART) {
		if (!(o->chart = realloc(o->chart, (size_t)(o->nchart + 1) * sizeof *o->chart)))
			abort();
		o->chart[o->nchart++] = s;
		putf(b, "<draw:frame draw:style-name=\"%s\" draw:layer=\"layout\"", graphic(o, s, "standard")), named(b, s), place(o, s);
		putf(b, "><draw:object xlink:href=\"./Object %d\" xlink:type=\"simple\" xlink:show=\"embed\" xlink:actuate=\"onLoad\"/>", o->nchart);
		for (int i = 0; s->chart->from == DECK_ODP && i < s->chart->npart; i++)
			if (*s->chart->part[i].dir)
				putf(b, "<draw:image xlink:href=\"./ObjectReplacements/Object %d\" xlink:type=\"simple\" xlink:show=\"embed\" xlink:actuate=\"onLoad\"/>", o->nchart);
		said(o, s), put(b, "</draw:frame>");
		return;
	}
	if (s->kind == SH_PIC) {
		if (!s->pic)
			return;
		o->pic[s->pic] = 1;
		putf(b, "<draw:frame draw:style-name=\"%s\" draw:layer=\"layout\"", graphic(o, s, "standard")), named(b, s), place(o, s);
		putf(b, "><draw:image xlink:href=\"Pictures/%d.%s\" xlink:type=\"simple\" xlink:show=\"embed\" xlink:actuate=\"onLoad\"><text:p/></draw:image>", s->pic, o->d->pool->pic[s->pic - 1].kind), said(o, s), put(b, "</draw:frame>");
		return;
	}
	if (s->kind == SH_LINE && !s->turn && !s->npath) {
		double x0 = s->flipx ? s->x + s->w : s->x, x1 = s->flipx ? s->x : s->x + s->w, y0 = s->flipy ? s->y + s->h : s->y, y1 = s->flipy ? s->y : s->y + s->h;
		int bent = strstr(s->geom, "bentConnector") != NULL, curved = strstr(s->geom, "curvedConnector") != NULL;
		putf(b, "<draw:%s draw:style-name=\"%s\" draw:layer=\"layout\"", bent || curved ? "connector" : "line", graphic(o, s, "standard")), named(b, s);
		if ((bent || curved) && s->nadj)
			adjusted(b, s);
		putf(b, "%s svg:x1=\"%.4fcm\" svg:y1=\"%.4fcm\" svg:x2=\"%.4fcm\" svg:y2=\"%.4fcm\"", curved ? " draw:type=\"curve\"" : "", CM(x0), CM(y0), CM(x1), CM(y1));
		if (bent || curved) {   /* (the line itself, so that it's where it was) */
			Path g = {0};
			geom_path(s, &g);
			putf(b, " svg:viewBox=\"0 0 %ld %ld\" svg:d=\"", lround(CM(s->w) * 1000) + 1, lround(CM(s->h) * 1000) + 1);
			for (int i = 0; i < g.n; i++)
				putf(b, "%s%ld %ld", i ? " L" : "M", lround(CM(g.xy[2 * i]) * 1000), lround(CM(g.xy[2 * i + 1]) * 1000));
			put(b, "\"");
			free(g.xy);
		}
		put(b, ">"), said(o, s), putf(b, "<text:p/></draw:%s>", bent || curved ? "connector" : "line");
		return;
	}
	if (s->hold && s->hold <= HOLD_BODY && master) {
		snprintf(parent, sizeof parent, "%s-%s", master, up[s->hold]);
		putf(b, "<draw:frame presentation:style-name=\"%s\" draw:layer=\"layout\" presentation:class=\"%s\"", graphic(o, s, parent), cls[s->hold]), named(b, s), place(o, s);
		if (shape_blank(s)) {
			put(b, " presentation:placeholder=\"true\"><draw:text-box/>"), said(o, s), put(b, "</draw:frame>");
			return;
		}
		put(b, " presentation:user-transformed=\"true\"><draw:text-box>");
		paragraphs(o, &s->text, 0, s->text.n), put(b, "</draw:text-box>"), said(o, s), put(b, "</draw:frame>");
		return;
	}
	if (s->kind == SH_SHAPE && !strcmp(s->geom, "rect") && !s->fill.kind && s->line == AUTO_COLOR && !s->flipx && !s->flipy) {   /* (only text) */
		putf(b, "<draw:frame draw:style-name=\"%s\" draw:layer=\"layout\"", graphic(o, s, "standard")), named(b, s), place(o, s), put(b, "><draw:text-box>");
		paragraphs(o, &s->text, 0, s->text.n), put(b, "</draw:text-box>"), said(o, s), put(b, "</draw:frame>");
		return;
	}
	putf(b, "<draw:custom-shape draw:style-name=\"%s\" draw:layer=\"layout\"", graphic(o, s, "standard")), named(b, s), place(o, s), put(b, ">"), said(o, s);
	paragraphs(o, &s->text, 0, s->text.n), outline(o, s), put(b, "</draw:custom-shape>");
}

/* ---- the files ---- */

#define NS_ "xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" xmlns:style=\"urn:oasis:names:tc:opendocument:xmlns:style:1.0\" xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\" xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\" xmlns:draw=\"urn:oasis:names:tc:opendocument:xmlns:drawing:1.0\" " \
	"xmlns:fo=\"urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:meta=\"urn:oasis:names:tc:opendocument:xmlns:meta:1.0\" xmlns:presentation=\"urn:oasis:names:tc:opendocument:xmlns:presentation:1.0\" xmlns:svg=\"urn:oasis:names:tc:opendocument:xmlns:svg-compatible:1.0\" " \
	"xmlns:script=\"urn:oasis:names:tc:opendocument:xmlns:script:1.0\" xmlns:dom=\"http://www.w3.org/2001/xml-events\" xmlns:smil=\"urn:oasis:names:tc:opendocument:xmlns:smil-compatible:1.0\" xmlns:anim=\"urn:oasis:names:tc:opendocument:xmlns:animation:1.0\" xmlns:deskpad=\"https://github.com/PlayNeth/Deskpad\" xmlns:loext=\"urn:org:documentfoundation:names:experimental:office:xmlns:loext:1.0\" office:version=\"1.3\""

static void part(ZipOut *z, const char *name, const Buf *b)
{
	zip_begin(z, name, 1);
	if (b->n)
		zip_write(z, b->p, b->n);
}

static void master_name(int g, char *out) { sprintf(out, "Design%d", g + 1); }

/* a design's styles for its titles and lists, which its slides' are made from */
static void master_styles(Out *o, Buf *b, int g)
{
	const Design *k = &o->d->design[g];
	const Doc *d = o->d->pool;
	char m[32];
	master_name(g, m);
	for (int hold = HOLD_TITLE; hold <= HOLD_BODY; hold++) {
		Para p = hold_para(o->d, k, hold, 0);
		Look l = d->look[p.look];
		Set s = d->set[p.set];
		para_free(&p);
		if (hold != HOLD_BODY) {
			putf(b, "<style:style style:name=\"%s-%s\" style:family=\"presentation\"><style:graphic-properties draw:stroke=\"none\" draw:fill=\"none\" draw:textarea-vertical-align=\"%s\"/>", m, hold == HOLD_TITLE ? "title" : "subtitle", hold == HOLD_TITLE ? "middle" : "top");
			setting(b, &s), look(b, &l), put(b, "</style:style>");
			continue;
		}
		int left[9], first[9];
		for (int i = 0; i < 9; i++) {
			level_set(o->d, &s, i, N_BULLET), left[i] = s.left, first[i] = s.first;
			Look v = l;
			v.size = (uint16_t)(l.size * level_part[i] / 100);
			if (!i) {
				putf(b, "<style:style style:name=\"%s-outline1\" style:family=\"presentation\"><style:graphic-properties draw:stroke=\"none\" draw:fill=\"none\">", m);
				for (int q = 1; q < 9; q++)
					left[q] = 450 + q * 540, first[q] = -450;
				putf(b, "<text:list-style style:name=\"%s-outline1\">", m), levels(b, &d->list[s.list - 1], left, first), put(b, "</text:list-style></style:graphic-properties>");
			} else
				putf(b, "<style:style style:name=\"%s-outline%d\" style:family=\"presentation\" style:parent-style-name=\"%s-outline%d\">", m, i + 1, m, i);
			setting(b, &s), look(b, &v), put(b, "</style:style>");
		}
	}
	putf(b, "<style:style style:name=\"%s-background\" style:family=\"presentation\"><style:graphic-properties draw:stroke=\"none\"", m), paint(o, b, &k->back), put(b, "/></style:style>");
	putf(b, "<style:style style:name=\"%s-notes\" style:family=\"presentation\"><style:graphic-properties draw:stroke=\"none\" draw:fill=\"none\"/><style:text-properties fo:font-size=\"12pt\" fo:font-family=\"'Liberation Sans'\"/></style:style>", m);
}

static void entry(Buf *mf, const char *path, const char *type)
{
	put(mf, "<manifest:file-entry manifest:full-path=\""), esc(mf, path, strlen(path)), put(mf, "\" manifest:media-type=\""), esc(mf, type, strlen(type)), put(mf, "\"/>");
}

/* each chart in a folder of its own: as it came, or made of what it shows when that was from another kind of file */
static void charts_out(const Out *o, ZipOut *z, Buf *mf)
{
	static const char ns[] = "xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" xmlns:style=\"urn:oasis:names:tc:opendocument:xmlns:style:1.0\" xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\" xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\" "
		"xmlns:fo=\"urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0\" xmlns:svg=\"urn:oasis:names:tc:opendocument:xmlns:svg-compatible:1.0\" xmlns:number=\"urn:oasis:names:tc:opendocument:xmlns:datastyle:1.0\" office:version=\"1.3\"";
	char t[320];
	for (int i = 0; i < o->nchart; i++) {
		const ChartDoc *c = o->chart[i]->chart;
		if (c->from != DECK_ODP) {
			snprintf(t, sizeof t, "Object %d/", i + 1), entry(mf, t, "application/vnd.oasis.opendocument.chart");
			snprintf(t, sizeof t, "Object %d/content.xml", i + 1), entry(mf, t, "text/xml");
			zip_begin(z, t, 1), plot_out_odf(z, &c->plot, ns, o->chart[i]->w / 72, o->chart[i]->h / 72);
			continue;
		}
		for (int k = 0; k < c->npart; k++) {
			const ChartPart *p = &c->part[k];
			snprintf(t, sizeof t, *p->dir ? "%s/Object %d" : "%sObject %d/%s", p->dir, i + 1, p->name), entry(mf, t, p->type);
			if (p->data)
				zip_begin(z, t, 1), zip_write(z, p->data, p->n);
		}
	}
}

int odp_save(Deck *d, const char *path)
{
	static const char *const smil[][2] = {{"", ""}, {"fade", "crossfade"}, {"pushWipe", "fromRight"}, {"barWipe", "leftToRight"}, {"slideWipe", "fromRight"}, {"barnDoorWipe", "vertical"}};
	Out o = {.d = d, .pic = calloc((size_t)d->pool->npic + 2, 1)};
	char t[64], m[32];
	char *used = calloc((size_t)d->ndesign + 1, 1);
	if (!o.pic || !used)
		abort();
	ZipOut *z = zip_make(path);
	if (!z) {
		free(o.pic), free(used);
		return -1;
	}
	/* the slides */
	o.styles = &o.auto_;
	for (int i = 0; i < d->n; i++) {
		const Slide *s = d->slide[i];
		Buf k = {0};
		used[s->design] = 1, master_name(s->design, m);
		put(&k, "<style:drawing-page-properties");
		if (s->back.kind)
			paint(&o, &k, &s->back), put(&k, " draw:background-size=\"full\"");
		putf(&k, " presentation:background-visible=\"true\" presentation:background-objects-visible=\"%s\" presentation:visibility=\"%s\" presentation:display-page-number=\"false\" presentation:display-footer=\"false\" presentation:display-date-time=\"false\"", s->plain ? "false" : "true", s->hidden ? "hidden" : "visible");
		if (s->trans)
			putf(&k, " presentation:transition-speed=\"%s\" smil:type=\"%s\" smil:subtype=\"%s\"", s->secs > 1.1f ? "slow" : s->secs > 0.6f ? "medium" : "fast", smil[s->trans][0], smil[s->trans][1]);
		if (s->stay > 0)
			putf(&k, " presentation:transition-type=\"automatic\" presentation:duration=\"PT%02dH%02dM%06.3fS\"", (int)s->stay / 3600, (int)s->stay / 60 % 60, fmod(s->stay, 60));
		put(&k, "/>");
		putf(&o.body, "<draw:page draw:name=\"page%d\" draw:style-name=\"%s\" draw:master-page-name=\"%s\">", i + 1, style(&o, "dp", "drawing-page", "", k.p), m);
		free(k.p);
		for (int j = 0; j < s->n; j++)
			shape(&o, &s->s[j], m);
		if (s->trans)
			putf(&o.body, "<anim:par presentation:node-type=\"timing-root\"><anim:par smil:begin=\"page%d.begin\"><anim:transitionFilter smil:dur=\"%.2fs\" smil:type=\"%s\" smil:subtype=\"%s\"/></anim:par></anim:par>", i + 1, s->secs, smil[s->trans][0], smil[s->trans][1]);
		put(&o.body, "<presentation:notes><draw:page-thumbnail draw:layer=\"layout\" svg:width=\"14.8cm\" svg:height=\"8.3cm\" svg:x=\"3.1cm\" svg:y=\"2.3cm\" presentation:class=\"page\"");
		putf(&o.body, " draw:page-number=\"%d\"/><draw:frame presentation:style-name=\"%s-notes\" draw:layer=\"layout\" svg:width=\"16.8cm\" svg:height=\"13.4cm\" svg:x=\"2.1cm\" svg:y=\"14.1cm\" presentation:class=\"notes\"><draw:text-box>", i + 1, m);
		paragraphs(&o, &s->notes, 0, s->notes.n);
		put(&o.body, "</draw:text-box></draw:frame></presentation:notes></draw:page>");
	}
	Buf slides = o.body, c = {0};
	/* the masters */
	Buf common = {0}, pages = {0}, sty = {0};
	o.body = (Buf){0}, o.styles = &o.master_auto, o.in_master = 1;
	for (int g = 0; g < d->ndesign; g++) {
		if (!used[g])
			continue;
		const Design *k = &d->design[g];
		Buf b = {0};
		master_name(g, m);
		master_styles(&o, &common, g);
		put(&b, "<style:drawing-page-properties draw:background-size=\"full\""), paint(&o, &b, &k->back), put(&b, "/>");
		o.body.n = 0;
		putf(&o.body, "<style:master-page style:name=\"%s\" style:display-name=\"", m), esc(&o.body, k->name, strlen(k->name));
		putf(&o.body, "\" style:page-layout-name=\"PM1\" draw:style-name=\"%s\" deskpad:colors=\"", style(&o, "dp", "drawing-page", "", b.p));
		for (int j = 0; j < C_COLORS + 2; j++)   /* (its palette, and where a title slide's words go: ours alone to read) */
			putf(&o.body, "%06x ", (j < C_COLORS ? k->color[j] : j == C_COLORS ? k->title : k->words) & 0xffffff);
		put(&o.body, "\" deskpad:first=\"");
		for (int j = 0; j < 8; j++)
			putf(&o.body, "%.2f ", k->at[j / 4][j % 4]);
		putf(&o.body, "%d\">", k->size[0]);
		free(b.p);
		for (int j = 0; j < k->n; j++)
			shape(&o, &k->s[j], NULL);
		for (int j = 2; j < 4; j++)
			putf(&o.body, "<draw:frame presentation:style-name=\"%s-%s\" draw:layer=\"backgroundobjects\" svg:width=\"%.4fcm\" svg:height=\"%.4fcm\" svg:x=\"%.4fcm\" svg:y=\"%.4fcm\" presentation:class=\"%s\" presentation:placeholder=\"true\"><draw:text-box/></draw:frame>", m, j == 2 ? "title" : "outline1", CM(k->at[j][2]), CM(k->at[j][3]), CM(k->at[j][0]), CM(k->at[j][1]), j == 2 ? "title" : "outline");
		put(&o.body, "</style:master-page>");
		buf_add(&pages, o.body.p, o.body.n);
	}
	put(&sty, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<office:document-styles " NS_ "><office:styles>");
	buf_add(&sty, buf_str(&o.drawn), o.drawn.n);
	put(&sty, "<draw:marker draw:name=\"Arrow\" svg:viewBox=\"0 0 20 30\" svg:d=\"M10 0l-10 30h20z\"/><draw:marker draw:name=\"Line_20_Arrow\" draw:display-name=\"Line Arrow\" svg:viewBox=\"0 0 1122 2243\" svg:d=\"M0 2108v17 17l12 42 30 34 38 21 43 4 29-8 30-21 25-26 13-34 343-1532 339 1520 13 42 29 34 39 21 42 4 42-12 34-30 21-42v-39-12l-4 4-440-1998-9-42-25-39-38-25-43-8-42 8-38 25-26 39-8 42z\"/>"
	          "<draw:marker draw:name=\"Circle\" svg:viewBox=\"0 0 1131 1131\" svg:d=\"M462 1118l-102-29-102-51-93-72-72-93-51-102-29-102-13-105 13-102 29-106 51-102 72-89 93-72 102-50 102-34 106-9 101 9 106 34 98 50 93 72 72 89 51 102 29 106 13 102-13 105-29 102-51 102-72 93-93 72-98 51-106 29-101 13z\"/><draw:marker draw:name=\"Diamond\" svg:viewBox=\"0 0 10 10\" svg:d=\"M5 0l5 5-5 5-5-5z\"/>"
	          "<draw:stroke-dash draw:name=\"Dashes\" draw:style=\"rect\" draw:dots1=\"1\" draw:dots1-length=\"400%\" draw:distance=\"200%\"/><draw:stroke-dash draw:name=\"Dots\" draw:style=\"rect\" draw:dots1=\"1\" draw:dots1-length=\"100%\" draw:distance=\"100%\"/>"
	          "<style:default-style style:family=\"graphic\"><style:graphic-properties draw:fill=\"solid\" draw:fill-color=\"#729fcf\" draw:stroke=\"solid\" svg:stroke-color=\"#3465a4\" svg:stroke-width=\"0cm\"/><style:paragraph-properties style:writing-mode=\"lr-tb\"/><style:text-properties fo:font-family=\"'Liberation Sans'\" fo:font-size=\"18pt\" fo:color=\"#000000\"/></style:default-style><style:style style:name=\"standard\" style:family=\"graphic\"/>");
	buf_add(&sty, buf_str(&common), common.n);
	putf(&sty, "</office:styles><office:automatic-styles><style:page-layout style:name=\"PM1\"><style:page-layout-properties fo:margin-top=\"0cm\" fo:margin-bottom=\"0cm\" fo:margin-left=\"0cm\" fo:margin-right=\"0cm\" fo:page-width=\"%.4fcm\" fo:page-height=\"%.4fcm\" style:print-orientation=\"landscape\"/></style:page-layout>", CM(d->w), CM(d->h));
	buf_add(&sty, buf_str(&o.master_auto), o.master_auto.n), put(&sty, "</office:automatic-styles><office:master-styles>"), buf_add(&sty, buf_str(&pages), pages.n), put(&sty, "</office:master-styles></office:document-styles>");
	put(&c, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<office:document-content " NS_ "><office:automatic-styles>"), buf_add(&c, buf_str(&o.auto_), o.auto_.n);
	put(&c, "</office:automatic-styles><office:body><office:presentation>"), buf_add(&c, buf_str(&slides), slides.n), put(&c, "</office:presentation></office:body></office:document-content>");
	zip_begin(z, "mimetype", 0), zip_put(z, "application/vnd.oasis.opendocument.presentation");
	part(z, "content.xml", &c), part(z, "styles.xml", &sty);
	Buf me = {0}, mf = {0};
	time_t now = time(NULL);
	strftime(t, sizeof t, "%Y-%m-%dT%H:%M:%S", localtime(&now));
	put(&me, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<office:document-meta " NS_ "><office:meta><meta:generator>Deskpad Show " DESKPAD_VERSION "</meta:generator><dc:title>"), esc(&me, d->title, strlen(d->title)), putf(&me, "</dc:title><dc:date>%s</dc:date></office:meta></office:document-meta>", t);
	part(z, "meta.xml", &me);
	put(&mf, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\" manifest:version=\"1.3\"><manifest:file-entry manifest:full-path=\"/\" manifest:version=\"1.3\" manifest:media-type=\"application/vnd.oasis.opendocument.presentation\"/>"
	         "<manifest:file-entry manifest:full-path=\"content.xml\" manifest:media-type=\"text/xml\"/><manifest:file-entry manifest:full-path=\"styles.xml\" manifest:media-type=\"text/xml\"/><manifest:file-entry manifest:full-path=\"meta.xml\" manifest:media-type=\"text/xml\"/>");
	for (int i = 1; i <= d->pool->npic; i++)
		if (o.pic[i]) {
			const Pic *p = &d->pool->pic[i - 1];
			snprintf(t, sizeof t, "Pictures/%d.%s", i, p->kind), zip_begin(z, t, 0), zip_write(z, p->data, p->n);
			putf(&mf, "<manifest:file-entry manifest:full-path=\"%s\" manifest:media-type=\"image/%s%s\"/>", t, pic_type(p->kind), p->kind);
		}
	charts_out(&o, z, &mf), put(&mf, "</manifest:manifest>"), part(z, "META-INF/manifest.xml", &mf);
	for (int i = 0; i < o.nmade; i++)
		free(o.made[i].key);
	free(o.chart), free(o.made), free(o.pic), free(used), free(o.body.p), free(slides.p), free(c.p), free(sty.p), free(common.p), free(pages.p), free(o.auto_.p), free(o.master_auto.p), free(o.drawn.p), free(me.p), free(mf.p);
	return zip_make_end(z);
}
