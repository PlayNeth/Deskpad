/* Word's files (.docx), read: the text itself, and what it's made of (docxin.h). docxout.c writes them. */
#include "../works/metafile.h"
#include "docxin.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* ---------- the text ---------- */

typedef struct { int kind, keep; char what[LINK_MOST + 100]; } Fld;   /* (kind: 0 its instructions are being read, 1 its result; keep: the result's shown) */

/* what the letters are like where we are; tab: the table's style, which: the parts of it (what the paragraph's own style says is over
   both) */
static void look_now(In *in, const char *pstyle, const char *rstyle, const WStyle *tab, unsigned which, const WStyle *normal, const Ops *direct, Look *l, int *hide)
{
	const WStyle *w = style_by(in, pstyle, 'p');
	if (tab) {
		*l = in->base;
		style_on(in, tab, l, NULL, 0), parts_on(in, tab, which, l, NULL), style_on(in, w ? w : normal, l, NULL, 0);
	} else
		*l = in->d->style[w && w->mine >= 0 ? w->mine : ST_NORMAL].look;
	if (rstyle)
		style_on(in, style_by(in, rstyle, 'c'), l, NULL, 0);
	*hide = 0;
	ops_on(direct, l, NULL, hide);
}

/* a table being read, as its style sees it: what it goes by (w:tblLook), and how many rows it has (0: not known) */
typedef struct { const WStyle *style; int look, rows, bands[2]; } Styled;
enum { BY_FIRST_ROW = 0x20, BY_LAST_ROW = 0x40, BY_FIRST_COL = 0x80, BY_LAST_COL = 0x100, NO_BANDS = 0x200, NO_VBANDS = 0x400 };

static unsigned parts_at(const Styled *s, const TableIn *t, int across)
{
	int first = (s->look & BY_FIRST_ROW) != 0, side = (s->look & BY_FIRST_COL) != 0;
	int top = first && t->r <= 0, foot = s->look & BY_LAST_ROW && s->rows > 1 && t->r == s->rows - 1, left = side && !t->c, right = s->look & BY_LAST_COL && t->nwidth > 1 && t->c + across >= t->nwidth;
	unsigned which = 1u << P_ALL | (unsigned)top << P_FIRST_ROW | (unsigned)foot << P_LAST_ROW | (unsigned)left << P_FIRST_COL | (unsigned)right << P_LAST_COL;
	if (!(s->look & NO_BANDS) && !top && !foot && t->r >= first)
		which |= 1u << ((t->r - first) / s->bands[0] % 2 ? P_BAND2 : P_BAND1);
	if (!(s->look & NO_VBANDS) && !left && !right)
		which |= 1u << ((t->c - side) / s->bands[1] % 2 ? P_VBAND2 : P_VBAND1);
	return which;
}

/* what's in the text but isn't read: what stands in for something else, what's gone, what it was before */
static int left_out(const char *n)
{
	static const char *const names[] = {"Fallback", "txbxContent", "pPrChange", "rPrChange", "tblPrChange", "tcPrChange", "sectPrChange", "tblPrEx", "tblGridChange", "numberingChange"};
	for (size_t i = 0; i < sizeof names / sizeof *names; i++)
		if (!strcmp(n, names[i]))
			return 1;
	return 0;
}

/* how many rows each of a part's tables has (a last row's looks are its own from its beginning): made when one asks */
static int *rows_in(In *in, const char *name, int *n)
{
	XmlPart f;
	Xml x;
	int k, skip = 0, deep = 0, *rows = NULL;
	*n = 0;
	if (!part_open(&in->z, name, &f, &x))
		return NULL;
	while ((k = xml_next(&x)) > 0) {
		if (k == XML_TEXT)
			continue;
		const char *t = xml_local(x.name);
		int go = k == XML_START;
		if (skip || (go && left_out(t)))
			skip += go ? 1 : -1;
		else if (!strcmp(t, "tbl")) {
			if (go && !deep++) {
				if (!(rows = realloc(rows, (size_t)(*n + 1) * sizeof *rows)))
					abort();
				rows[(*n)++] = 0;
			} else if (!go && deep)
				deep--;
		} else if (go && deep == 1 && !strcmp(t, "tr"))
			rows[*n - 1]++;
	}
	part_shut(in->d, &f, &x, k);
	return rows;
}

/* ---------- notes ---------- */

static int numbered_by(const char *v)
{
	static const char *const n[] = {"lowerLetter", "upperLetter", "lowerRoman", "upperRoman"};
	for (int i = 0; v && i < 4; i++)
		if (!strcmp(v, n[i]))
			return N_LOWER + i;
	return N_DECIMAL;
}

/* a note's number come to in the text: the note, its text to be read later. Its number + 1 */
static int note_met(In *in, int end, const char *id)
{
	int n = id ? doc_note(in->d, end, NULL) : 0;
	if (!n)
		return 0;
	if (!(in->nref & 63) && !(in->ref = realloc(in->ref, (size_t)(in->nref + 64) * sizeof *in->ref)))
		abort();
	snprintf(in->ref[in->nref].id, sizeof in->ref->id, "%.31s", id), in->ref[in->nref++].note = n;
	return n;
}

/* the paragraphs of a part of the document, as they're read */
typedef struct {
	In *in;
	Doc *d;
	const char *name;                /* (the part) */
	int text;                        /* (which of the document's texts they go in) */
	Text *b;                         /* (that text: d->text may move) */
	Para *p;                         /* (the paragraph we're in, or NULL) */
	int skip;                        /* (how deep in something that's left out) */
	/* a paragraph's */
	int inp, ppr, bord, tabs, breaks;   /* (in it; in its settings, their lines, their tab stops; breaks: a page has ended: 2, the next one is on another) */
	char pstyle[64];
	Ops pp, mark;                    /* (what its settings say; and of its end's letters) */
	uint16_t rev[2], end;            /* (the change we're in: put in, taken out; and this paragraph's end's) */
	/* its letters' */
	int inr, rpr, in_t, hide, own;   /* (own: a note whose own mark comes next) */
	char rstyle[64];
	Ops rp;
	uint32_t link;
	Look now;
	const WStyle *normal;
	/* fields, one in another */
	Fld fld[8]; int nfld, instr;
	char field_link[LINK_MOST];
	/* a table's */
	TableIn *tab;
	int one, nested, ntab, nrows, *rows;   /* (one: it's all there is, a table in a cell so wide; nested: how deep in others that aren't kept; ntab: which one it is; nrows: how many each of them has, in rows; -1: not counted yet) */
	int tcell, tcb, shaded;          /* (in a cell; in its lines, 1, or a cell's, 2; the cell says what's behind it) */
	Styled ts;
	CellLook cell;
	/* the page's */
	int sect, kinds;                 /* (kinds: how notes are numbered is being said, 1 + end) */
} Body;

static int skipped(const Body *u)   /* (in a field's instructions, or in what it shows, which we work out ourselves) */
{
	return u->nfld > 0 && !(u->fld[u->nfld - 1].kind == 1 && u->fld[u->nfld - 1].keep);
}

static void look_there(Body *u)   /* (in now: how what's written there looks) */
{
	look_now(u->in, u->pstyle, *u->rstyle ? u->rstyle : NULL, u->tab && !u->nested ? u->ts.style : NULL, u->tab && u->ts.style ? parts_at(&u->ts, u->tab, u->cell.across) : 0, u->normal, &u->rp, &u->now, &u->hide);
	u->now.link = u->link ? u->link : *u->field_link ? doc_word(u->d, u->field_link) : 0, u->now.rev = u->rev[1] ? u->rev[1] : u->rev[0];
}

static void words_in_body(Body *u, const Xml *x)
{
	Doc *d = u->d;
	if (u->instr && u->nfld) {
		size_t at = strlen(u->fld[u->nfld - 1].what);
		text_whole(u->fld[u->nfld - 1].what + at, sizeof u->fld->what - at, x->text, x->ntext);
	} else if (u->in_t && u->p && u->hide && !skipped(u) && !u->skip)
		d->lost |= LOST_UNSEEN;
	else if (u->in_t && u->p && !skipped(u) && !u->skip) {
		look_there(u);
		if (u->own)
			text_whole(d->note[u->own - 1].own, sizeof d->note->own, x->text, x->ntext), u->own = 0;
		else
			para_add(u->p, x->text, (int)x->ntext, doc_look(d, &u->now));
	}
}

/* put in or taken out, on the record (what's moved: out of one place, into another) */
static void change_in(Body *u, const Xml *x, const char *n, int go)
{
	Doc *d = u->d;
	int out = *n == 'd' || n[4] == 'F';
	if (!u->inp)   /* (rows, or what's between paragraphs) */
		d->lost |= go && u->tab ? LOST_FORMAT : 0;
	else if (u->ppr)
		u->end = go ? doc_rev(d, out, xml_at(x, "author"), xml_at(x, "date")) : u->end;
	else if (go || u->rev[out])
		u->rev[out] = go ? doc_rev(d, out, xml_at(x, "author"), xml_at(x, "date")) : 0;
}

static int table_in(Body *u, Xml *x, int go)   /* (it begins, or ends. 1: it was all we were to read) */
{
	Doc *d = u->d;
	if (go && u->tab && !u->nested && u->in->inner < 6) {
		int inner = doc_text(d), wide = u->tab->c < u->tab->nwidth ? u->tab->width[u->tab->c] - 2 * u->tab->pad : 0;
		u->in->inner++, (void)body_in(u->in, x, NULL, inner, NULL, wide > 0 ? wide : 1440), u->in->inner--;
		u->b = &d->text[u->text];   /* (there are more of them now) */
		cells_put(d, u->text, inner, u->tab->r < 0 ? 0 : u->tab->r, u->tab->c), u->p = NULL, u->inp = 0;
	} else if (go && u->tab)
		u->nested++, d->lost |= LOST_TABLES;
	else if (go) {
		u->tab = tablein_new(u->b->n), u->ts = (Styled){.look = BY_FIRST_ROW, .bands = {1, 1}}, u->ntab++;
	} else if (u->nested)
		u->nested--;
	else if (u->tab) {
		tablein_end(d, u->b, u->tab, u->one ? u->one : (int)((d->page.w - d->page.left - d->page.right) * 20));
		u->tab = NULL;
		if (u->one)
			return 1;
	}
	return 0;
}

static void table_style(Body *u, const Xml *x)
{
	u->ts.style = style_by(u->in, xml_at(x, "val"), 't');
	int deep = 0, line = 0, bands[2] = {0, 0};
	for (const WStyle *w = u->ts.style; w && deep++ < 24; w = *w->base ? style_by(u->in, w->base, 't') : NULL) {   /* (the nearest that says) */
		if (w->line && !line)
			line = u->tab->line = w->line, u->tab->color = w->color;
		for (int i = 0; i < 2; i++)
			if (!bands[i] && w->bands[i] > 0)
				bands[i] = u->ts.bands[i] = w->bands[i];
	}
}

static void table_parts(Body *u, const Xml *x)   /* (which of its parts stand out) */
{
	const char *v;
	static const char *const by[] = {"firstRow", "lastRow", "firstColumn", "lastColumn", "noHBand", "noVBand"};
	if ((v = xml_at(x, "val")))
		u->ts.look = (int)strtoul(v, NULL, 16);
	for (int i = 0; i < 6; i++)
		if ((v = xml_at(x, by[i])))
			u->ts.look = *v == '1' || *v == 't' || !strcmp(v, "on") ? u->ts.look | BY_FIRST_ROW << i : u->ts.look & ~(BY_FIRST_ROW << i);
	if (u->ts.style && u->ts.look & BY_LAST_ROW) {
		if (u->nrows < 0 && u->name)
			u->rows = rows_in(u->in, u->name, &u->nrows);
		u->ts.rows = u->rows && u->ntab <= u->nrows ? u->rows[u->ntab - 1] : 0;
	}
}

static void cell_in(Body *u, int go)   /* (it begins, or ends) */
{
	if (go) {
		u->tab->r = u->tab->r < 0 ? 0 : u->tab->r;
		u->cell = (CellLook){1, 1, 0, 0, AUTO_COLOR};
		u->tcell = 1, u->shaded = 0;
	} else {
		if (!u->shaded && u->ts.style)
			u->cell.fill = parts_fill(u->in, u->ts.style, parts_at(&u->ts, u->tab, u->cell.across));
		tablein_cell(u->tab, u->cell), u->tab->c += u->cell.across, u->tcell = 0;
	}
}

static void table_lines(Body *u, const Xml *x, const char *n)
{
	uint32_t c = 0;
	int w = border_at(x, &c);
	if (u->tcb == 1 && (!strcmp(n, "insideH") || !strcmp(n, "bottom") || !strcmp(n, "top")))
		u->tab->line = w ? w : !strcmp(n, "insideH") ? 0 : u->tab->line, u->tab->color = w ? c : u->tab->color;
	else if (u->tcb == 2 && w && !u->tab->line)
		u->tab->line = w, u->tab->color = c;
}

/* what a table, its rows and its cells say of themselves. 0: it's something else */
static int table_part(Body *u, const Xml *x, const char *n, int go)
{
	const char *v;
	if (!u->tab || u->nested)
		return 0;
	if (!strcmp(n, "tblStyle") && go)
		table_style(u, x);
	else if (go && !strcmp(n, "tblLook"))
		table_parts(u, x);
	else if (go && !strcmp(n, "gridCol")) {
		if (u->tab->nwidth < 63)
			u->tab->width[u->tab->nwidth++] = num_at(x, "w", 0);
	} else if (go && !strcmp(n, "tr")) {
		u->tab->r++, u->tab->c = 0, u->tcell = 0;
	} else if (go && !strcmp(n, "gridBefore"))
		u->tab->c = num_at(x, "val", 0) > 0 && num_at(x, "val", 0) < 60 ? num_at(x, "val", 0) : 0;
	else if (go && !strcmp(n, "trHeight")) {
		if (u->tab->r >= 0 && u->tab->r < 2048)
			u->tab->height[u->tab->r] = num_at(x, "val", 0);
	} else if (go && !strcmp(n, "tblHeader"))
		u->tab->head |= u->tab->r == 0;
	else if (!strcmp(n, "tc"))
		cell_in(u, go);
	else if (go && u->tcell && !u->inp && !strcmp(n, "gridSpan"))
		u->cell.across = (uint8_t)(num_at(x, "val", 1) < 1 ? 1 : num_at(x, "val", 1) > 63 ? 63 : num_at(x, "val", 1));
	else if (go && u->tcell && !u->inp && !strcmp(n, "vMerge"))
		u->cell.gone = (v = xml_at(x, "val")) && !strcmp(v, "restart") ? 0 : 2;
	else if (go && u->tcell && !u->inp && !strcmp(n, "vAlign"))
		u->cell.valign = (v = xml_at(x, "val")) && !strcmp(v, "center") ? 1 : v && !strcmp(v, "bottom") ? 2 : 0;
	else if (go && !u->inp && !strcmp(n, "shd")) {
		if (u->tcell)
			u->cell.fill = shade_at(x), u->shaded = 1;
	} else if (!u->inp && (!strcmp(n, "tblBorders") || !strcmp(n, "tcBorders")))
		u->tcb = go ? *(n + 1) == 'b' ? 1 : 2 : 0;
	else if (go && u->tcb)
		table_lines(u, x, n);
	else if (go && !u->inp && u->tab->r < 0 && !strcmp(n, "jc"))
		u->tab->align = (v = xml_at(x, "val")) && !strcmp(v, "center") ? A_CENTER : v && (!strcmp(v, "right") || !strcmp(v, "end")) ? A_END : A_START;
	else
		return 0;
	return 1;
}

static void para_begun(Body *u)
{
	u->p = text_push(u->b), u->inp = 1, u->inr = 0, u->link = 0, u->rev[0] = u->rev[1] = u->end = 0;
	if (u->tab)
		u->p->row = u->tab->r < 0 ? 0 : u->tab->r, u->p->col = u->tab->c;
	u->pp.n = u->rp.n = u->mark.n = 0, *u->pstyle = *u->rstyle = 0;
}

/* how it's set: its style, its list's indents, and what it says itself */
static Set para_set(Body *u, const WStyle *w, int m)
{
	Doc *d = u->d;
	Set s = d->style[m].set;
	if (u->tab && u->ts.style) {   /* (in a table: what the table's style sets, under what its own does) */
		s = (Set){.line = 240, .fill = AUTO_COLOR, .rule = AUTO_COLOR};
		ops_on(&u->in->defaults, NULL, &s, NULL), style_on(u->in, u->ts.style, NULL, &s, 0), parts_on(u->in, u->ts.style, u->nested ? 0 : parts_at(&u->ts, u->tab, u->cell.across), NULL, &s), style_on(u->in, w ? w : u->normal, NULL, &s, 0);
	}
	int numbered = 0;
	for (int i = 0; i < u->pp.n; i++)
		numbered |= u->pp.o[i].op == O_NUM || u->pp.o[i].op == O_LEVEL;
	if (numbered) {   /* (its list's indents, and then its own) */
		for (int i = 0; i < u->pp.n; i++)
			if (u->pp.o[i].op == O_NUM || u->pp.o[i].op == O_LEVEL) {
				Ops only = {&u->pp.o[i], 1, 1};
				ops_on(&only, NULL, &s, NULL);
			}
		if (s.list)
			s.left = d->list[s.list - 1].lv[s.level].left, s.first = -d->list[s.list - 1].lv[s.level].hang;
		else
			s.left = s.first = 0;
	}
	ops_on(&u->pp, NULL, &s, NULL);
	if (s.rtl)   /* (Word's "left" there is where it starts) */
		for (int i = 0; i < u->pp.n; i++)
			if (u->pp.o[i].op == O_ALIGN && u->pp.o[i].w)
				s.align = s.align == A_START ? A_START : A_END;
	s.style = (uint16_t)m, s.breaks |= u->breaks == 2;
	s.left = s.left < -7000 ? -7000 : s.left > 20000 ? 20000 : s.left;
	return s;
}

static void para_ended(Body *u)
{
	Doc *d = u->d;
	WStyle *w = style_by(u->in, u->pstyle, 'p');
	int m = w && w->mine >= 0 ? w->mine : ST_NORMAL, was = u->breaks;
	Set s = para_set(u, w, m);
	u->p->set = doc_set(d, &s), u->breaks = 0;
	u->rp.n = 0, *u->rstyle = 0;
	for (int i = 0; i < u->mark.n; i++)
		op_add(&u->rp, u->mark.o[i].op, u->mark.o[i].v, u->mark.o[i].w, u->mark.o[i].s);
	look_there(u);
	u->now.link = 0, u->now.rev = 0;
	u->p->look = doc_look(d, &u->now), u->p->rev = u->end;
	d->style[m].used = 1;
	if (was == 2 && !u->p->n && u->b->n > 1) {   /* (nothing after a page break: it's the next one that goes to the page) */
		para_free(&u->b->p[--u->b->n]);
		u->breaks = 2;
	}
	u->inp = 0, u->p = NULL;
}

/* what a section says: its page, its headers and footers */
static void section_part(Body *u, const Xml *x, const char *n)
{
	Doc *d = u->d;
	const char *v;
	if (u->kinds && !strcmp(n, "numFmt"))
		d->notes[u->kinds - 1] = numbered_by(xml_at(x, "val"));
	else if (!strcmp(n, "pgSz")) {
		double w = num_at(x, "w", 11906) / 20.0, h = num_at(x, "h", 16838) / 20.0;
		if (w >= 72 && h >= 72 && w < 4000 && h < 4000)
			d->page.w = w, d->page.h = h, d->page.across = w > h;
	} else if (!strcmp(n, "pgMar")) {
		Sheet *g = &d->page;
		g->left = num_at(x, "left", 1440) / 20.0, g->right = num_at(x, "right", 1440) / 20.0, g->top = abs(num_at(x, "top", 1440)) / 20.0, g->bottom = abs(num_at(x, "bottom", 1440)) / 20.0;
		g->head = num_at(x, "header", 720) / 20.0, g->foot = num_at(x, "footer", 720) / 20.0;
		if (g->left + g->right > g->w - 36)
			g->left = g->right = 36;
		if (g->top + g->bottom > g->h - 72)
			g->top = g->bottom = 36;
	} else if (!strcmp(n, "titlePg"))
		d->page.other_first = on_at(x);
	else if ((!strcmp(n, "headerReference") || !strcmp(n, "footerReference")) && xml_at(x, "id")) {
		v = xml_at(x, "type");
		int which = !v || !strcmp(v, "default") ? -1 : *v == 'e' ? 2 : 0;
		snprintf(which < 0 ? u->in->head[*n == 'f'] : u->in->other[which + (*n == 'f')], sizeof *u->in->head, "%.63s", xml_at(x, "id"));
	} else if (!strcmp(n, "cols") && num_at(x, "num", 1) > 1)
		d->lost |= LOST_SECTIONS;
}

static void letters_setting(Body *u, const Xml *x, const char *n)
{
	const char *v;
	if (!strcmp(n, "rStyle") && (v = xml_at(x, "val")))
		text_whole(u->rstyle, sizeof u->rstyle, v, strlen(v));
	else if (!strcmp(n, "shd"))
		op_add(&u->rp, O_BACK, (int32_t)shade_at(x), 0, NULL);
	else
		setting_in(u->in, x, n, &u->rp);
	for (int i = u->rp.n; i == u->rp.n && i; i = 0)
		if (u->rp.o[i - 1].op == O_HIDE)
			u->hide = u->rp.o[i - 1].v;
}

static void link_in(Body *u, const Xml *x, int go)
{
	Doc *d = u->d;
	const char *v;
	const Rel *r = go ? rel_by(u->in, xml_at(x, "id")) : NULL;
	Buf to = {0};
	u->link = 0;
	if (go) {
		if (r)
			buf_add(&to, r->to, strlen(r->to));
		if ((v = xml_at(x, "anchor")))
			buf_add(&to, "#", 1), buf_add(&to, v, strlen(v));
		u->link = to.n ? doc_word(d, to.p) : 0, d->lost |= *buf_str(&to) == '#' ? LOST_FIELDS : 0;
		free(to.p);
	}
}

static void field_put(Body *u, int kind)
{
	look_there(u);
	u->now.field = (uint16_t)kind, para_add(u->p, OBJECT, 3, doc_look(u->d, &u->now));
}

static void field_in(Body *u, const Xml *x, int go)   /* (one that says it all in one piece) */
{
	Doc *d = u->d;
	if (go && u->nfld < 8) {
		Fld *q = &u->fld[u->nfld++];
		*q = (Fld){.kind = 1};
		snprintf(q->what, sizeof q->what, "%s", xml_at(x, "instr") ? xml_at(x, "instr") : "");
		int fk = field_kind(q->what);
		q->keep = !fk, d->lost |= fk || strstr(q->what, "HYPERLINK") ? 0 : LOST_FIELDS;
		if (fk && u->p)
			field_put(u, fk);
	} else if (!go && u->nfld)
		u->nfld--;
}

static void field_part(Body *u, const char *v)   /* (one in pieces: what it is, what it shows, its end) */
{
	Doc *d = u->d;
	if (!strcmp(v, "begin")) {
		if (u->nfld < 8)
			u->fld[u->nfld++] = (Fld){0};
	} else if (u->nfld && !strcmp(v, "separate")) {
		Fld *q = &u->fld[u->nfld - 1];
		int fk = field_kind(q->what);
		const char *h = strstr(q->what, "HYPERLINK");
		q->kind = 1, q->keep = !fk && !(u->nfld > 1 && !u->fld[u->nfld - 2].keep), d->lost |= fk || h ? 0 : LOST_FIELDS;
		if (h)
			link_said(h, u->field_link, sizeof u->field_link), d->lost |= *u->field_link == '#' ? LOST_FIELDS : 0;
		if (fk && u->p)
			field_put(u, fk);
	} else if (u->nfld && !strcmp(v, "end")) {
		Fld *q = &u->fld[u->nfld - 1];
		int fk = q->kind ? 0 : field_kind(q->what);
		if (fk && u->p)
			field_put(u, fk);
		u->nfld--, *u->field_link = 0;
	}
}

static void break_in(Body *u, const Xml *x)   /* (of a line, or of a page) */
{
	Doc *d = u->d;
	const char *v = xml_at(x, "type");
	if (v && !strcmp(v, "page") && !u->tab) {   /* (what follows is another paragraph, at the top of a page) */
		WStyle *w = style_by(u->in, u->pstyle, 'p');
		Set s = d->style[w && w->mine >= 0 ? w->mine : ST_NORMAL].set;
		ops_on(&u->pp, NULL, &s, NULL);
		s.style = (uint16_t)(w && w->mine >= 0 ? w->mine : ST_NORMAL), s.breaks |= u->breaks == 2;
		int empty = !u->p->n;
		look_there(u);
		if (empty && u->b->n > 1 && !u->b->p[u->b->n - 2].table && !s.list) {   /* (a paragraph with nothing before the break: only the break) */
			u->breaks = 2;
		} else {
			s.after = 0;
			u->p->set = doc_set(d, &s), u->p->look = doc_look(d, &u->now);
			u->p = text_push(u->b), u->breaks = 2;
		}
	} else if (!v || strcmp(v, "column")) {
		look_there(u);
		para_add(u->p, "\n", 1, doc_look(d, &u->now));
	}
}

static void symbol_in(Body *u, const Xml *x, const char *v)
{
	Doc *d = u->d;
	char o[5];
	const char *font = xml_at(x, "font");
	int c = (int)(strtoul(v, NULL, 16) & 0xffff), is = symbol_char(c, font ? font : "");
	look_there(u);
	if (is == c && font)   /* (one of that font's own) */
		look_font(&u->now, font);
	para_add(u->p, o, utf8_put((uint32_t)is, o), doc_look(d, &u->now));
}

/* what's among a run's letters and isn't one. 0: it's something else, or it isn't shown */
static int letters_part(Body *u, const Xml *x, const char *n)
{
	const char *v;
	if (!u->inr || !u->p || u->hide || skipped(u))
		return 0;
	if (!strcmp(n, "tab") || !strcmp(n, "ptab"))
		look_there(u), para_add(u->p, "\t", 1, doc_look(u->d, &u->now));
	else if (!strcmp(n, "br") || !strcmp(n, "cr"))
		break_in(u, x);
	else if (!strcmp(n, "noBreakHyphen"))
		look_there(u), para_add(u->p, "\xe2\x80\x91", 3, doc_look(u->d, &u->now));
	else if (!strcmp(n, "sym") && (v = xml_at(x, "char")))
		symbol_in(u, x, v);
	else
		return 0;
	return 1;
}

static void note_in(Body *u, const Xml *x, const char *n)
{
	Doc *d = u->d;
	const char *v;
	if (!u->p || u->hide || skipped(u))
		return;
	int note = u->in->root == BODY && !u->in->deep ? note_met(u->in, *n == 'e', xml_at(x, "id")) : 0;
	u->b = &d->text[u->text];   /* (there's another of them now) */
	if (!note) {
		d->lost |= LOST_NOTES;
		return;
	}
	look_there(u);
	u->now.field = FIELD_NOTE, u->now.note = (uint16_t)note, u->now.link = 0, para_add(u->p, OBJECT, 3, doc_look(d, &u->now));
	u->own = (v = xml_at(x, "customMarkFollows")) && (*v == '1' || *v == 't' || !strcmp(v, "on")) ? note : 0;
}

static void drawn_in(Body *u, Xml *x, const char *n)
{
	Doc *d = u->d;
	int vml = *n != 'd', seen = u->p && !u->hide && !skipped(u);
	look_there(u);
	Look l = u->now;
	Kept *k = *n == 'o' ? kept_new(KEPT_OBJECT) : NULL;
	int kept = k ? kept_xml(k, x, &u->in->names) : 0;
	Node *t = k ? kept_tree(k->xml.p, k->xml.n, NULL, NULL) : tree_from(x, words_in, u->in);
	if (k) {   /* (another program's: its picture's shown. One that only has a picture is one) */
		const char *v;
		for (int i = 0; i < k->nlink; i++) {   /* (its relations by their own names again, to find the picture) */
			char m[16];
			snprintf(m, sizeof m, "%c%03d", KEPT_MARK, i % 1000);
			for (Node *a = t ? t->kid : NULL; a; a = a->next)
				for (Node *b = a->kid; b; b = b->next)
					for (int j = 0; j < b->nat; j++)
						if (!strcmp(b->at[j].v, m) && (v = strdup(k->link[i].id)))
							free(b->at[j].v), b->at[j].v = (char *)v;
		}
		int ole = kid(t, "OLEObject") || kid(t, "objectEmbed") || kid(t, "objectLink");
		if (!ole || !seen || kept || kept_parts(k, &u->in->z, rel_to, u->in))
			d->lost |= ole && seen ? LOST_OBJECTS : 0, kept_drop(k), kept = 0;
		else
			kept = kept_put(d, k);
	}
	u->b = &d->text[u->text];   /* (there may be more of them now) */
	if (seen)
		vml ? vml_in(u->in, t, u->p, &l, kept) : drawing_in(u->in, t, u->p, &l);
	u->b = &d->text[u->text];   /* (and more yet: a watermark's words) */
	tree_free(t);
}

/* an equation (x is at it, and then past it) */
static void sum_there(Body *u, Xml *x)
{
	Doc *d = u->d;
	Kept *k = kept_new(KEPT_SUM);
	int bad = kept_xml(k, x, &u->in->names) || kept_parts(k, &u->in->z, rel_to, u->in);
	u->rp.n = 0, *u->rstyle = 0, u->hide = 0;
	if (bad || !u->p || skipped(u)) {
		d->lost |= bad ? LOST_SHAPES : 0, kept_drop(k);
		return;
	}
	Node *t = kept_tree(k->xml.p, k->xml.n, NULL, NULL);
	k->say = sum_said(t), tree_free(t);
	look_there(u);
	Look l = u->now;
	l.field = FIELD_SUM, l.kept = (uint16_t)kept_put(d, k), l.link = 0;
	if (l.kept)
		para_add(u->p, OBJECT, 3, doc_look(d, &l));
	else
		d->lost |= LOST_SHAPES;
}

/* an element begins (go) or ends: the first of these that it is */
static void body_part(Body *u, Xml *x, const char *n, int go)
{
	Doc *d = u->d;
	const char *v;
	if (table_part(u, x, n, go))
		return;
	if (!strcmp(n, "p")) {
		if (go)
			para_begun(u);
		else if (u->p)
			para_ended(u);
	} else if (!strcmp(n, "pPr"))
		u->ppr = go;
	else if (!strcmp(n, "pBdr"))
		u->bord = go;
	else if (u->bord && go) {
		uint32_t c;
		if (!strcmp(n, "bottom") && border_at(x, &c))
			op_add(&u->pp, O_UNDERLINE, (int32_t)c, 0, NULL);
	} else if (!strcmp(n, "tabs"))
		u->tabs = go;
	else if (!strcmp(n, "sectPr")) {
		if (go && u->ppr)
			d->lost |= LOST_SECTIONS;
		u->sect = go;
	} else if (u->sect && (!strcmp(n, "footnotePr") || !strcmp(n, "endnotePr")))
		u->kinds = go ? *n == 'f' ? 1 : 2 : 0;
	else if (u->sect && go)
		section_part(u, x, n);
	else if (!strcmp(n, "rPr"))
		u->rpr = go;
	else if (u->ppr && go && u->rpr) {
		if (strcmp(n, "tab"))
			setting_in(u->in, x, n, &u->mark);
		if (!strcmp(n, "shd"))
			op_add(&u->mark, O_BACK, (int32_t)shade_at(x), 0, NULL);
	} else if (u->ppr && go) {
		if (!strcmp(n, "pStyle") && (v = xml_at(x, "val")))
			text_whole(u->pstyle, sizeof u->pstyle, v, strlen(v));
		else if (!strcmp(n, "shd"))
			op_add(&u->pp, O_FILL, (int32_t)shade_at(x), 0, NULL);
		else if (strcmp(n, "tab") || u->tabs)
			setting_in(u->in, x, n, &u->pp);
	} else if (!strcmp(n, "r")) {
		u->inr = go, u->own = 0;
		if (go)
			u->rp.n = 0, *u->rstyle = 0, u->hide = 0;
	} else if (u->inr && u->rpr && go)
		letters_setting(u, x, n);
	else if (!strcmp(n, "hyperlink"))
		link_in(u, x, go);
	else if (!strcmp(n, "fldSimple"))
		field_in(u, x, go);
	else if (u->inr && go && !strcmp(n, "fldChar") && (v = xml_at(x, "fldCharType")))
		field_part(u, v);
	else if (!strcmp(n, "instrText") || !strcmp(n, "delInstrText"))
		u->instr = go;
	else if (u->inr && (!strcmp(n, "t") || !strcmp(n, "delText")))
		u->in_t = go;
	else if (go && letters_part(u, x, n))
		;
	else if (u->inr && go && (!strcmp(n, "footnoteReference") || !strcmp(n, "endnoteReference")))
		note_in(u, x, n);
	else if (u->inr && go && u->p && u->in->noting && !u->hide && (!strcmp(n, "footnoteRef") || !strcmp(n, "endnoteRef"))) {
		look_there(u);
		u->now.field = FIELD_MARK, u->now.note = (uint16_t)u->in->noting, para_add(u->p, OBJECT, 3, doc_look(d, &u->now));
	} else if (go && !strcmp(n, "commentReference"))
		d->lost |= LOST_COMMENTS;
	else if (go && (!strcmp(n, "oMath") || !strcmp(n, "oMathPara")))
		sum_there(u, x);
	else if (go && (!strcmp(n, "drawing") || !strcmp(n, "pict") || !strcmp(n, "object")))
		drawn_in(u, x, n);
}

/* the paragraphs of a part (name), or (until) of an element of one: into one of the document's texts. begun: it's a table in a cell, that
   x has come to; how wide the cell is */
int body_in(In *in, Xml *x, const char *name, int text, const char *until, int begun)
{
	Body u = {.in = in, .d = in->d, .name = name, .text = text, .b = &in->d->text[text], .one = begun, .nrows = -1, .cell = {1, 1, 0, 0, AUTO_COLOR}};
	int k;
	text_clear(u.b);
	for (int i = 0; i < in->nst; i++)
		u.normal = in->st[i].kind == 'p' && !strcasecmp(in->st[i].name, "normal") ? &in->st[i] : u.normal;
	while ((k = begun ? XML_START : xml_next(x)) > 0) {
		begun = 0;
		if (k == XML_TEXT) {
			words_in_body(&u, x);
			continue;
		}
		const char *n = xml_local(x->name);
		int go = k == XML_START;
		if (go)
			names_seen(&in->names, x);
		if (u.skip) {
			u.skip += go ? 1 : -1;
			continue;
		}
		if (!go && until && !strcmp(n, until))
			break;
		if (go && left_out(n))
			in->d->lost |= *n == 't' && n[1] == 'x' ? LOST_SHAPES : *n == 'F' ? 0 : LOST_FORMAT, u.skip = 1;
		else if (!strcmp(n, "ins") || !strcmp(n, "del") || !strcmp(n, "moveFrom") || !strcmp(n, "moveTo"))
			change_in(&u, x, n, go);
		else if (strcmp(n, "tbl"))
			body_part(&u, x, n, go);
		else if (table_in(&u, x, go))
			break;
	}
	if (u.tab)   /* (a file cut short) */
		tablein_end(in->d, u.b, u.tab, 9000);
	free(u.pp.o), free(u.rp.o), free(u.mark.o), free(u.rows);
	return k;
}

static void text_in(In *in, const char *name, int text)
{
	XmlPart f;
	Xml x;
	if (part_open(&in->z, name, &f, &x))
		in->root = text, part_shut(in->d, &f, &x, body_in(in, &x, name, text, NULL, 0));
}

/* the notes' texts: footnotes.xml, or endnotes.xml */
static void notes_in(In *in, int end)
{
	Doc *d = in->d;
	const char *part = end ? "word/endnotes.xml" : "word/footnotes.xml", *each = end ? "endnote" : "footnote", *v;
	XmlPart f;
	Xml x;
	int k, some = 0;
	for (int i = 0; i < in->nref; i++)
		some |= d->note[in->ref[i].note - 1].end == end;
	if (!some || !part_open(&in->z, part, &f, &x))
		return;
	while ((k = xml_next(&x)) > 0) {
		if (k != XML_START || strcmp(xml_local(x.name), each))
			continue;
		int n = 0;
		for (int i = 0; (v = xml_at(&x, "id")) && i < in->nref && !n; i++)
			if (d->note[in->ref[i].note - 1].end == end && !strcmp(in->ref[i].id, v) && !d->text[d->note[in->ref[i].note - 1].text].n)
				n = in->ref[i].note;
		if (!n) {
			past_it(&x);
			continue;
		}
		in->noting = in->root = n, (void)body_in(in, &x, NULL, d->note[n - 1].text, each, 0), in->noting = 0;
	}
	part_shut(d, &f, &x, k);
}

/* a part with relations of its own: a header or a footer (text), or the notes (0) */
static void part_in(In *in, const char *part, int text, int end)
{
	char rels[700];
	const char *base = strrchr(part, '/');
	Rel *was = in->rel;
	int nwas = in->nrel;
	in->rel = NULL;
	snprintf(rels, sizeof rels, "word/_rels/%.500s.rels", base ? base + 1 : part);
	rels_in(in, rels);
	if (text)
		text_in(in, part, text);
	else
		notes_in(in, end);
	free(in->rel);
	in->rel = was, in->nrel = nwas;
}

int docx_load(Doc *d, const char *path)
{
	In in = {.d = d};
	XmlPart f;
	ZipIn macros;
	Xml x;
	int k, t = 0, kinds = 0;
	if (zip_open(&in.z, path) != 0)
		return -1;
	theme_in(&in), numbering_in(&in), styles_in(&in), styles_mine(&in);
	d->page.w = 612, d->page.h = 792;
	in.art = (Art){&in, theme_color, picture_by};
	rels_in(&in, "word/_rels/document.xml.rels");
	text_in(&in, "word/document.xml", BODY);
	int bad = d->text[BODY].n == 0;
	if (part_open(&in.z, "word/settings.xml", &f, &x)) {
		while ((k = xml_next(&x)) > 0)
			if (k == XML_START && !strcmp(xml_local(x.name), "doNotUseHTMLParagraphAutoSpacing"))
				d->adds = on_at(&x);
			else if (k == XML_START && !strcmp(xml_local(x.name), "evenAndOddHeaders"))
				d->page.other_even = on_at(&x);
			else if (k == XML_START && !strcmp(xml_local(x.name), "trackRevisions"))
				d->tracking = on_at(&x);
			else if (k != XML_TEXT && (!strcmp(xml_local(x.name), "footnotePr") || !strcmp(xml_local(x.name), "endnotePr")))
				kinds = k == XML_START ? *xml_local(x.name) == 'f' ? 1 : 2 : 0;
			else if (k == XML_START && kinds && !strcmp(xml_local(x.name), "numFmt"))
				d->notes[kinds - 1] = numbered_by(xml_at(&x, "val"));
		part_shut(d, &f, &x, k);
	}
	for (int i = 0; i < TEXTS - HEADER; i++) {
		const char *own = i < 2 ? in.head[i] : in.other[i - 2];
		const Rel *r = *own && margin_there(d, HEADER + i) ? rel_by(&in, own) : NULL;
		char to[LINK_MOST];
		if (!r)
			continue;
		snprintf(to, sizeof to, "%s", r->to);
		part_in(&in, to, HEADER + i, 0);
	}
	part_in(&in, "word/footnotes.xml", 0, 0), part_in(&in, "word/endnotes.xml", 0, 1);
	for (int i = 0; i < d->nnote; i++)
		note_marked(d, i + 1);
	free(in.ref);
	for (int i = 0; i < in.npart; i++)   /* (the page's known now) */
		if (in.part[i].wide > 0)
			in.part[i].w->s->w = (d->page.w - d->page.left - d->page.right) * in.part[i].wide;
		else
			drawn_placed(d, in.part[i].w, in.part[i].x, in.part[i].y, in.part[i].gw, in.part[i].gh);
	free(in.part);
	for (int i = HEADER; i < TEXTS; i++)
		if (!d->text[i].n) {
			Para *p = text_push(&d->text[i]);
			Set s = d->style[ST_NORMAL].set;
			s.after = 0, s.line = 240, s.spacing = SP_TIMES;
			p->look = doc_look(d, &d->style[ST_NORMAL].look), p->set = doc_set(d, &s);
		}
	if (part_open(&in.z, "docProps/core.xml", &f, &x)) {
		while ((k = xml_next(&x)) > 0)
			if (k != XML_TEXT)
				t = k == XML_START ? *xml_local(x.name) == 't' ? 1 : !strcmp(xml_local(x.name), "creator") ? 2 : !strcmp(xml_local(x.name), "created") ? 3 : 0 : 0;
			else if (t == 1)
				text_whole(d->title, 250, x.text, x.ntext);
			else if (t)
				text_whole(t == 2 ? d->author : d->made, t == 2 ? sizeof d->author : sizeof d->made, x.text, x.ntext);
		part_shut(d, &f, &x, k);
	}
	if (zip_entry(&in.z, "word/vbaProject.bin", &macros) == 0)
		d->lost |= LOST_MACROS, zip_end(&macros);
	for (int i = 0; i < in.nst; i++) {
		free(in.st[i].ops.o);
		for (int k = 0; k < PARTS; k++)
			free(in.st[i].part[k].ops.o);
	}
	names_free(&in.names), free(in.st), free(in.rel), free(in.ab), free(in.num), free(in.defaults.o);
	zip_close(&in.z);
	return bad ? -1 : 0;
}
