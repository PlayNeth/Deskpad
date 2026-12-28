/* Rich text (.rtf): what WordPad saved, and what programs give each other through the clipboard. */
#include "files.h"
#include "../works/metafile.h"
#include "kept.h"

#include <ctype.h>
#include <iconv.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* ---------- read ---------- */

enum { D_TEXT, D_SKIP, D_FONTS, D_COLORS, D_STYLES, D_TITLE, D_PICT, D_FIELD, D_MARK, D_LISTS, D_LEVEL, D_REVS };   /* (where a group's text goes; MARK: a list's own number or bullet; LISTS: the lists there are; LEVEL: how a level of one is written; REVS: who made changes) */
typedef struct { Look l; Set s; int dest, uc, style, font, into, intbl, itap, ls, hidden; struct { int on, who; uint32_t when; } rev[2]; uint32_t link; } RtfState;   /* (itap: how deep in tables its paragraph is; rev: put in, taken out, on the record: by whom, when) */
typedef struct { int n; char name[48]; int cp; } FontIn;
typedef struct { TableIn *tab; int text, col, *edge, nedge, cedge, left0; } Level;   /* (a table being read, in which text; each of its cells' right edge) */
typedef struct { int cellx[64], fills[64], joins[64], sits[64], ncell, gaph, brdr, brdrw, brdrcf, vm, sit, rowat, high, head, align; } RowIn;   /* (what a row is said to be like; sits: a cell's text at its top, middle, bottom) */
enum { LEVELS = 7, STYLES = 600, LISTS = 2000 };
typedef struct {
	Doc *d;
	RtfState st[256];
	int n, cp, text, deff;
	FontIn *font; int nfont;
	uint32_t color[512]; int ncolor, rgb, any_rgb;
	struct { int n, mine; } style[STYLES]; int nstyle;
	Buf name, pict, field, mark;
	int pw, ph, pwg, phg, psx, psy, bin;
	Para *p, *held;                  /* (held: the one a note's number is in, while the note is read) */
	Level t[LEVELS];                 /* (the body's table, one in its cell, one in that one's) */
	int deep;                        /* (which of them we're in) */
	RowIn row, outer;                /* (outer: the row's that the table in its cell is in, while that one's are told) */
	int root;                        /* (the text those are in: the body, or a header while it's read) */
	struct { Level t[LEVELS]; int deep; RowIn row, outer; } aside;   /* (the body's, meanwhile) */
	int lists[256], sh;
	struct { int id, mine; List l; } *kind; int nkind;   /* (the table of lists) */
	struct { int id, ls; } over[LISTS]; int nover, lv;
	char (*who)[64]; int nwho;       /* (those who made changes) */
	int paged, side, outline;        /* (paged: the next paragraph begins a page; side: it's a paragraph's border that's told of) */
} In;

#define S (&in->st[in->n])

static void columns(In *in, Level *v);
static void table_stop(In *in);

/* into the table that's so deep, for what's next: one in the cell we're in begun, or those that are over put in theirs */
static void level(In *in, int deep)
{
	deep = !in->t[0].tab || deep < 0 ? 0 : deep < LEVELS ? deep : LEVELS - 1;
	while (in->deep < deep) {
		Level *v = &in->t[++in->deep];
		v->text = doc_text(in->d), v->tab = tablein_new(0), v->tab->r = 0, v->col = v->nedge = 0;
	}
	while (in->deep > deep) {
		Level *v = &in->t[in->deep--], *u = v - 1;
		columns(in, v), tablein_end(in->d, &in->d->text[v->text], v->tab, 7200), v->tab = NULL;
		cells_put(in->d, u->text, v->text, u->tab->r, u->col);
	}
}

static Para *para(In *in)
{
	if (!in->p) {
		if (in->text == in->root)
			level(in, S->intbl ? S->itap - 1 : 0);
		const Level *v = &in->t[in->deep];
		int cells = in->text == in->root && v->tab;
		in->p = text_push(&in->d->text[cells ? v->text : in->text]);
		if (cells)
			in->p->row = v->tab->r, in->p->col = v->col;
	}
	return in->p;
}

/* the paragraph that what's come to goes in: what isn't in the table any more is after it */
static Para *para_here(In *in)
{
	if (!in->p && in->text == in->root && in->t[0].tab && !S->intbl && in->t[0].tab->r > 0)
		table_stop(in);
	return para(in);
}

static uint16_t rev_of(In *in)   /* (what's come to: put in, or taken out) */
{
	const RtfState *s = S;
	const int k = s->rev[1].on ? 1 : 0;
	const uint32_t t = s->rev[k].when;
	char when[24] = "";
	if (!s->rev[k].on)
		return 0;
	if (t)
		snprintf(when, sizeof when, "%04u-%02u-%02uT%02u:%02u:00", 1900 + (t >> 20 & 511), t >> 16 & 15, t >> 11 & 31, t >> 6 & 31, t & 63);
	return doc_rev(in->d, k, s->rev[k].who >= 0 && s->rev[k].who < in->nwho ? in->who[s->rev[k].who] : "", when);
}

static void put(In *in, const char *t, int n)
{
	RtfState *s = S;
	if (n <= 0)
		return;
	switch (s->dest) {
	case D_TEXT:
		if (!s->hidden) {
			Look l = s->l;
			l.link = s->link, l.rev = rev_of(in);
			para_add(para_here(in), t, n, doc_look(in->d, &l));
		} else
			in->d->lost |= LOST_UNSEEN;
		break;
	case D_FONTS: case D_STYLES: case D_TITLE: case D_LEVEL: case D_REVS: buf_add(&in->name, t, (size_t)n); break;
	case D_FIELD: buf_add(&in->field, t, (size_t)n); break;
	case D_MARK: buf_add(&in->mark, t, (size_t)n); break;
	case D_PICT:
		for (int i = 0; i < n; i++)
			if (isxdigit((unsigned char)t[i]))
				buf_add(&in->pict, t + i, 1);
		break;
	default: break;
	}
}

static int list_for(In *in, int ls, const char *mark)
{
	int bullet = 1, kind = N_BULLET;
	List l;
	for (int i = 0; i < in->nover; i++)
		for (int k = 0; in->over[i].ls == ls && k < in->nkind; k++)
			if (in->kind[k].id == in->over[i].id)
				return in->kind[k].mine = in->kind[k].mine ? in->kind[k].mine : doc_list(in->d, &in->kind[k].l);
	for (const char *q = mark; *q; q++)
		if (isdigit((unsigned char)*q))
			bullet = 0, kind = N_DECIMAL;
	if (bullet && mark[0] && isalpha((unsigned char)mark[0]) && (mark[1] == '.' || mark[1] == ')'))
		kind = isupper((unsigned char)mark[0]) ? N_UPPER : N_LOWER;
	int key = (ls & 63) * 4 + (kind == N_BULLET ? 0 : kind == N_DECIMAL ? 1 : kind == N_LOWER ? 2 : 3);
	if (!in->lists[key]) {
		list_usual(&l, kind);
		in->lists[key] = doc_list(in->d, &l);
	}
	return in->lists[key];
}

/* RTF's left and right are the page's, whichever way the paragraph reads (which may come after) */
enum { UNSAID = 9 };
static uint8_t side_of(const Set *s) { return s->align == UNSAID ? A_START : s->rtl && s->align == A_START ? A_END : s->rtl && s->align == A_END ? A_START : s->align; }

static void para_end(In *in)
{
	RtfState *s = S;
	Para *p = para(in);
	Set t = s->s;
	t.style = (uint16_t)s->style, t.align = side_of(&t);
	if (in->mark.n || s->ls) {
		t.list = (uint16_t)list_for(in, s->ls, in->mark.n ? buf_str(&in->mark) : "\xe2\x80\xa2");
		in->mark.n = 0;
	}
	if (in->paged && in->text == BODY)
		t.breaks = 1, in->paged = 0;
	p->set = doc_set(in->d, &t);
	Look l = s->l;
	l.link = 0, l.pic = 0;
	p->look = doc_look(in->d, &l), p->rev = rev_of(in);
	in->p = NULL;
}

/* its columns, from every row's edges: a cell that ends past more than one is over them all */
static void columns(In *in, Level *v)
{
	TableIn *t = v->tab;
	int e[63], n = 0;
	Text *b = &in->d->text[v->text];
	for (int i = 0; i < v->nedge; i++) {
		int k = 0, x = v->edge[i];
		while (k < n && e[k] < x - 30)
			k++;
		if ((k < n && e[k] <= x + 30) || n == 63)
			continue;
		memmove(&e[k + 1], &e[k], (size_t)(n - k) * sizeof *e);
		e[k] = x, n++;
	}
	if (!n || v->nedge != t->ncell)
		return;
	int p = t->from;
	t->cols = n;
	for (int i = 0, at = 0; i < t->ncell; i++) {
		CellIn *c = &t->cell[i];
		int k = at, was = c->col;
		if (!i || t->cell[i - 1].r != c->r)
			at = k = 0;
		while (k < n - 1 && e[k] < v->edge[i] - 30)
			k++;
		c->col = at > n - 1 ? n - 1 : at, c->c.across = (uint8_t)(k - at + 1 < 1 ? 1 : k - at + 1);
		for (; p < b->n && b->p[p].row == c->r && b->p[p].col == was; p++)
			b->p[p].col = c->col + 1000;   /* (the thousand: done with) */
		at = k + 1;
	}
	for (p = t->from; p < b->n; p++)
		b->p[p].col = b->p[p].col % 1000;
	t->nwidth = n;
	for (int i = 0; i < n; i++)
		t->width[i] = e[i] - (i ? e[i - 1] : v->left0);
}

static void table_stop(In *in)
{
	Level *v = in->t;
	if (v->tab) {
		level(in, 0), columns(in, v), v->nedge = 0;
		tablein_end(in->d, &in->d->text[v->text], v->tab, (int)((in->d->page.w - in->d->page.left - in->d->page.right) * 20));
		v->tab = NULL, in->p = NULL;
	}
}

/* a header's or a footer's text begins; and ends: the body goes on as it was */
static void margin_begin(In *in, int text)
{
	if (in->root == BODY) {
		memcpy(in->aside.t, in->t, sizeof in->t), memset(in->t, 0, sizeof in->t);
		in->aside.deep = in->deep, in->aside.row = in->row, in->aside.outer = in->outer, in->deep = 0;
	} else   /* (in another: that one's over) */
		table_stop(in);
	in->p = NULL, in->text = in->root = text;
	text_clear(&in->d->text[text]);
}

static void margin_end(In *in)
{
	table_stop(in);
	for (int i = 0; i < LEVELS; i++)
		free(in->t[i].edge);
	memcpy(in->t, in->aside.t, sizeof in->t);
	in->deep = in->aside.deep, in->row = in->aside.row, in->outer = in->aside.outer, in->root = BODY;
}

static void plain(In *in)
{
	RtfState *s = S;
	s->l = in->d->style[ST_NORMAL].look;
	memset(s->rev, 0, sizeof s->rev);
	s->l.size = 24, s->hidden = 0, s->font = in->deff;
	for (int i = 0; i < in->nfont; i++)
		if (in->font[i].n == in->deff)
			look_font(&s->l, in->font[i].name);
}

static void pard(In *in)
{
	RtfState *s = S;
	s->s = (Set){.line = 240, .fill = AUTO_COLOR, .rule = AUTO_COLOR, .align = UNSAID};
	s->style = 0, s->intbl = s->itap = 0, s->ls = 0;
}

static int page_of(int charset)
{
	switch (charset) {
	case 128: return 932;
	case 129: return 949;
	case 134: return 936;
	case 136: return 950;
	case 161: return 1253;
	case 162: return 1254;
	case 177: return 1255;
	case 178: return 1256;
	case 186: return 1257;
	case 204: return 1251;
	case 222: return 874;
	case 238: return 1250;
	default: return 0;
	}
}

static int page_now(const In *in)   /* (the font's own code page) */
{
	int cp = in->cp;
	for (int k = 0; k < in->nfont; k++)
		if (in->font[k].n == in->st[in->n].font && in->font[k].cp)
			cp = in->font[k].cp;
	return cp;
}

static int first_of_two(int cp, unsigned char c)   /* (the first byte of a letter that's two, in the Japanese and Chinese and Korean pages) */
{
	return cp == 932 ? (c >= 0x81 && c < 0xa0) || (c >= 0xe0 && c < 0xfd) : (cp == 936 || cp == 949 || cp == 950) && c > 0x80 && c < 0xff;
}

static void coded(In *in, const char *t, size_t n)   /* (bytes in the font's own code page) */
{
	int cp = page_now(in);
	size_t left = n * 4 + 1;   /* (none is longer than that in UTF-8) */
	char name[24], *out = grown(NULL, left), *i = (char *)t, *o = out;
	snprintf(name, sizeof name, "CP%d", cp == 10000 ? 1252 : cp);
	iconv_t c = iconv_open("UTF-8", name);
	if (c == (iconv_t)-1)
		c = iconv_open("UTF-8", "CP1252");
	while (c != (iconv_t)-1 && n && iconv(c, &i, &n, &o, &left) == (size_t)-1 && n)
		i++, n--;
	if (c != (iconv_t)-1)
		iconv_close(c);
	put(in, out, (int)(o - out));
	free(out);
}

static void picture_end(In *in)
{
	Buf *b = &in->pict;
	size_t n = in->bin ? b->n : b->n / 2;
	uint8_t *d = in->bin ? (uint8_t *)b->p : malloc(n + 1);
	const char *kind;
	int w, h;
	for (size_t i = 0; !in->bin && d && i < n; i++) {
		char x[3] = {b->p[2 * i], b->p[2 * i + 1], 0};
		d[i] = (uint8_t)strtoul(x, NULL, 16);
	}
	if (d && n && pic_kind(d, n, &kind, &w, &h)) {
		Look l = S->l;
		l.pic = (uint16_t)doc_pic(in->d, d, n, kind, w, h), l.field = 0, l.rev = rev_of(in);
		l.pw = in->pwg > 0 ? in->pwg * in->psx / 100 : w * 15, l.ph = in->phg > 0 ? in->phg * in->psy / 100 : h * 15;
		l.pw = l.pw < 20 ? 20 : l.pw > 31000 ? 31000 : l.pw, l.ph = l.ph < 20 ? 20 : l.ph > 31000 ? 31000 : l.ph;
		if (l.pic)
			para_add(para_here(in), OBJECT, 3, doc_look(in->d, &l));
	} else if (n)
		in->d->lost |= LOST_SHAPES;
	if (!in->bin)
		free(d);
	b->n = 0, in->bin = 0;
}

static void group_end(In *in)
{
	RtfState was = *S;
	if (!in->n)
		return;
	in->n--;
	if (was.dest == D_PICT && S->dest != D_PICT) {
		RtfState keep = *S;
		*S = was, S->dest = D_TEXT;
		picture_end(in);
		*S = keep;
	} else if (was.dest == D_TITLE && S->dest != D_TITLE)
		text_whole(in->d->title, 250, buf_str(&in->name), in->name.n), in->name.n = 0;
	else if (was.dest == D_STYLES && S->dest == D_STYLES && in->name.n) {
		char *q = strchr(in->name.p, ';');
		if (q)
			*q = 0;
		static const struct { const char *n; int m; } same[] = {{"Normal", ST_NORMAL}, {"Title", ST_TITLE}, {"Subtitle", ST_SUBTITLE}, {"heading 1", ST_H1}, {"heading 2", ST_H2}, {"heading 3", ST_H3}, {"heading 4", ST_H4}, {"Quote", ST_QUOTE}};
		if (in->nstyle < STYLES) {
			int m = -1;
			char id[16];
			for (size_t i = 0; i < sizeof same / sizeof *same; i++)
				m = !strcasecmp(in->name.p, same[i].n) ? same[i].m : m;
			if (m < 0) {
				snprintf(id, sizeof id, "S%d", was.style);
				(void)doc_style(in->d, in->name.p, id), m = in->d->nstyle - 1;
				in->d->style[m].outline = in->outline;
			}
			Style *t = &in->d->style[m];
			in->style[in->nstyle].n = was.style, in->style[in->nstyle++].mine = m;
			t->look = was.l, t->set = was.s, t->set.align = side_of(&was.s), t->set.style = (uint16_t)m, t->set.list = 0;
		}
		in->name.n = 0, in->outline = 0;
	} else if (was.dest == D_REVS && in->name.n) {   /* (one of them) */
		in->name.p[strcspn(in->name.p, ";")] = 0;
		if (!(in->who = realloc(in->who, (size_t)(in->nwho + 1) * sizeof *in->who)))
			abort();
		text_whole(in->who[in->nwho++], sizeof *in->who, in->name.p, strlen(in->name.p)), in->name.n = 0;
	} else if (was.dest == D_LEVEL && S->dest != D_LEVEL) {   /* (how long it is, its letters, and the levels whose numbers go in it as their own number) */
		ListLevel *v = &in->kind[in->nkind - 1].l.lv[in->lv];
		size_t at = 0;
		for (size_t i = 1; i < in->name.n && in->name.p[i] != ';' && at + 5 < sizeof v->text; i++)
			if ((uint8_t)in->name.p[i] < 9 && v->kind != N_BULLET)
				v->text[at++] = '%', v->text[at++] = (char)('1' + in->name.p[i]);
			else
				v->text[at++] = in->name.p[i];
		while (at && ((uint8_t)v->text[at - 1] & 0xc0) == 0x80 && at + 5 >= sizeof v->text)   /* (no character cut) */
			at--;
		v->text[at] = 0, in->name.n = 0;
	} else if (was.dest == D_FIELD && S->dest != D_FIELD) {
		const char *t = buf_str(&in->field);
		const int kind = field_kind(t);
		char to[LINK_MOST];
		link_said(t, to, sizeof to);
		if (*to)   /* (till the field's group ends: its result is in it) */
			S->link = doc_word(in->d, to), in->d->lost |= *to == '#' ? LOST_FIELDS : 0;
		else if (kind) {
			Look l = was.l;
			l.field = (uint16_t)kind, l.pic = 0, l.rev = rev_of(in);
			para_add(para_here(in), OBJECT, 3, doc_look(in->d, &l));
			S->into = 1;   /* (its result isn't wanted) */
		} else if (!strstr(t, "HYPERLINK"))
			in->d->lost |= LOST_FIELDS;
		in->field.n = 0;
	}
	if (in->text != BODY && was.uc != S->uc && was.uc >= 1000) {   /* (a header's or footer's group, or a note's) */
		RtfState keep = *S;
		*S = was;
		if (in->p)
			para_end(in);
		if (in->root != BODY)
			margin_end(in);
		*S = keep, in->text = BODY, in->p = in->held, in->held = NULL;
	}
}

/* a note's text begins: its number was just before it, or whatever it has instead of one */
static void note_begin(In *in)
{
	RtfState *s = S;
	Doc *d = in->d;
	Para *p = para_here(in);
	int last = p->n ? on_char(p->t, p->n, p->n, 1) : 0;
	Look l = p->n ? d->look[para_look_at(p, last)] : s->l;
	int numbered = p->n >= 3 && l.field == FIELD_NOTE && !l.note, n;
	char own[16] = "";
	if (!numbered && p->n && l.flags & L_SUP && !l.field && !l.pic)
		text_whole(own, sizeof own, p->t + last, (size_t)(p->n - last));
	if (!(n = doc_note(d, 0, own))) {
		s->dest = D_SKIP, d->lost |= LOST_NOTES;
		return;
	}
	if (numbered || *own)
		para_cut(p, last, p->n);
	else
		l = s->l;
	l.field = FIELD_NOTE, l.note = (uint16_t)n, l.link = 0, l.pic = 0, l.flags = (uint16_t)((l.flags & ~L_SUB) | L_SUP);
	para_add(p, OBJECT, 3, doc_look(d, &l));
	in->held = p, in->p = NULL, in->text = d->note[n - 1].text, s->uc += 1000;
	pard(in), plain(in);
}

static int numbered_by(const char *w)   /* (the end of \ftnnar, \aftnnrlc: how notes are numbered) */
{
	static const char *const n[] = {"ar", "alc", "auc", "rlc", "ruc"};
	for (int i = 0; i < 5; i++)
		if (!strcmp(w, n[i]))
			return N_DECIMAL + i;
	return N_DECIMAL;
}

static uint32_t color(const In *in, int i) { return i > 0 && i < in->ncolor ? in->color[i] : AUTO_COLOR; }

static void row_end(In *in, Level *v)
{
	const RowIn *w = &in->row;
	int left = w->rowat, n = w->ncell < v->col ? w->ncell : v->col;
	TableIn *t = v->tab;
	t->c = 0;
	for (int i = 0; i < v->col && i < 63; i++) {
		CellLook c = {1, 1, (uint8_t)(i < n && w->joins[i] == 2 ? 2 : 0), (uint8_t)(i < n ? w->sits[i] : 0), i < n ? color(in, w->fills[i]) : AUTO_COLOR};
		tablein_cell(t, c), t->c++;
		if (v->nedge == v->cedge && !(v->edge = realloc(v->edge, (size_t)(v->cedge = v->cedge ? v->cedge * 2 : 64) * sizeof *v->edge)))
			abort();
		v->edge[v->nedge++] = i < n ? w->cellx[i] : left + 720, v->left0 = w->rowat;
		left = i < n ? w->cellx[i] : left + 720;
	}
	if (!t->line && w->brdr == 3)   /* (its width: twips, as we have it eighths of a point) */
		t->line = w->brdrw > 0 ? clampi((w->brdrw * 2 + 2) / 5, 1, 96) : 4, t->color = color(in, w->brdrcf) == AUTO_COLOR ? 0 : color(in, w->brdrcf);
	t->pad = w->gaph;
	if (t->r < 2048)
		t->height[t->r] = w->high;
	if (!t->r)
		t->head = w->head, t->align = w->align;
	t->r++, v->col = 0, in->p = NULL;
}

#define IS(x) (!strcmp(w, x))

/* The control words, by what they're about. Each says whether it was one of its own (0: it's to be looked for among the next); on: it's
 * there, and not as \b0 */

static int group_word(In *in, const char *w, int v)   /* (what this group's for) */
{
	RtfState *s = S;
	Doc *d = in->d;
	if (IS("fonttbl")) s->dest = D_FONTS;
	else if (IS("colortbl")) s->dest = D_COLORS, in->ncolor = 0;
	else if (IS("stylesheet")) s->dest = D_STYLES;
	else if (IS("title") && s->dest == D_SKIP) s->dest = D_TITLE;
	else if (IS("revtbl")) s->dest = D_REVS, in->name.n = 0;
	else if (IS("listtable") || IS("listoverridetable")) s->dest = D_LISTS;
	else if (IS("info") || IS("generator") || IS("themedata") || IS("colorschememapping") || IS("latentstyles") || IS("datastore") || IS("xmlnstbl") || IS("rsidtbl") || IS("mmathPr") || IS("nonshppict") ||
	         IS("bkmkstart") || IS("bkmkend") || IS("filetbl") || IS("pgdsctbl") || IS("wgrffmtfilter") || IS("fontemb") || IS("falt") || IS("panose") || IS("blipuid") || IS("picprop") || IS("shptxt") || IS("shprslt") || IS("sp") || IS("objdata") || IS("pnseclvl")) s->dest = D_SKIP;
	else if (IS("footnote")) {
		if (s->dest == D_TEXT && in->text == BODY)
			note_begin(in);
		else
			d->lost |= s->dest == D_TEXT ? LOST_NOTES : 0, s->dest = D_SKIP;
	} else if (IS("ftnalt")) { if (note_with(d, in->text)) d->note[note_with(d, in->text) - 1].end = 1; }
	else if (!strncmp(w, "ftnn", 4)) d->notes[0] = numbered_by(w + 4);
	else if (!strncmp(w, "aftnn", 5)) d->notes[1] = numbered_by(w + 5);
	else if (IS("annotation") || IS("atnid") || IS("atnauthor")) s->dest = D_SKIP, d->lost |= LOST_COMMENTS;
	else if (IS("listtext") || IS("pntext")) s->dest = D_MARK, in->mark.n = 0;
	else if (IS("pn")) s->dest = D_SKIP;
	else if (IS("fldinst")) s->dest = D_FIELD, in->field.n = 0;
	else if (IS("fldrslt")) { if (s->into || in->st[in->n - (in->n > 0)].into) s->dest = D_SKIP; }
	else if (IS("pict")) s->dest = s->dest == D_SKIP ? D_SKIP : D_PICT, in->pict.n = 0, in->pwg = in->phg = 0, in->psx = in->psy = 100, in->bin = 0;
	else if (IS("header") || IS("footer") || IS("headerr") || IS("footerr") || IS("headerf") || IS("footerf") || IS("headerl") || IS("footerl")) {
		int t = (*w == 'h' ? HEADER : FOOTER) + (w[6] == 'f' ? 2 : w[6] == 'l' ? 4 : 0);
		if (s->dest == D_TEXT) {
			margin_begin(in, t), s->uc += 1000;
		}
	} else if (IS("ansicpg")) in->cp = v;
	else if (IS("deff")) in->deff = v;
	else if (IS("uc")) s->uc = s->uc >= 1000 ? 1000 + v : v;
	else return 0;
	return 1;
}

static void font_word(In *in, const char *w, int v)
{
	RtfState *s = S;
	if (IS("f")) {
		if (!(in->font = realloc(in->font, (size_t)(in->nfont + 1) * sizeof *in->font)))
			abort();
		in->font[in->nfont++] = (FontIn){.n = v}, in->name.n = 0;
	} else if (IS("fcharset") && in->nfont)
		in->font[in->nfont - 1].cp = page_of(v), s->font = in->font[in->nfont - 1].n;
}

static void color_word(In *in, const char *w, int v)
{
	int sh = IS("red") ? 16 : IS("green") ? 8 : IS("blue") ? 0 : -1;
	if (sh >= 0)
		in->rgb |= (v & 255) << sh, in->any_rgb = 1;
}

static void list_word(In *in, const char *w, int v)   /* (in the table of lists, or that of which paragraphs have them) */
{
	RtfState *s = S;
	ListLevel *l = in->nkind ? &in->kind[in->nkind - 1].l.lv[in->lv < 0 ? 0 : in->lv] : NULL;
	if (IS("list") && in->nkind < LISTS) {
		if (!(in->kind = realloc(in->kind, (size_t)(in->nkind + 1) * sizeof *in->kind)))
			abort();
		in->kind[in->nkind].id = in->kind[in->nkind].mine = 0, list_usual(&in->kind[in->nkind++].l, N_BULLET), in->lv = -1;
	} else if (IS("listlevel")) in->lv = in->lv < 8 ? in->lv + 1 : 8;
	else if (IS("listoverride") && in->nover < LISTS) in->over[in->nover].ls = -1, in->over[in->nover++].id = 0;
	else if (IS("ls") && in->nover) in->over[in->nover - 1].ls = v;
	else if (IS("listid") && in->nover) in->over[in->nover - 1].id = v;
	else if (IS("listid") && l) in->kind[in->nkind - 1].id = v;
	else if (l && in->lv >= 0 && !in->nover) {
		if (IS("levelnfc") || IS("levelnfcn")) l->kind = (uint8_t)(v == 23 ? N_BULLET : v == 1 ? N_BIG_ROMAN : v == 2 ? N_ROMAN : v == 3 ? N_UPPER : v == 4 ? N_LOWER : v == 255 ? N_NOTHING : N_DECIMAL);
		else if (IS("levelstartat")) l->from = v;
		else if (IS("li")) l->left = v;
		else if (IS("fi")) l->hang = -v;
		else if (IS("leveltext")) s->dest = D_LEVEL, in->name.n = 0;
		else if (IS("levelnumbers")) s->dest = D_SKIP;
	}
}

static void picture_word(In *in, const char *w, int v)
{
	if (IS("picwgoal")) in->pwg = v;
	else if (IS("pichgoal")) in->phg = v;
	else if (IS("picscalex")) in->psx = v < 1 ? 100 : v;
	else if (IS("picscaley")) in->psy = v < 1 ? 100 : v;
}

static int text_word(In *in, const char *w, int v)   /* (what ends, and what begins again) */
{
	RtfState *s = S;
	Doc *d = in->d;
	if (IS("par") || IS("sect")) {
		if (s->dest != D_TEXT)
			return 1;
		if (!s->intbl && in->t[0].tab && in->text == in->root && !in->row.ncell)
			table_stop(in);
		int ends = in->text == in->root && in->t[0].tab && !s->intbl;
		if (ends && !in->p)
			table_stop(in);
		para_end(in);
		if (IS("sect"))
			d->lost |= LOST_SECTIONS;
	} else if (IS("line")) put(in, "\n", 1);
	else if (IS("tab")) put(in, "\t", 1);
	else if (IS("page") && s->dest == D_TEXT) {
		if (in->p)
			para_end(in);
		in->paged = in->text == BODY;
	} else if (IS("pard")) pard(in), in->side = 0;
	else if (IS("plain")) plain(in);
	else if (IS("s")) {
		s->style = 0;
		if (s->dest == D_STYLES)
			s->style = v;
		else
			for (int i = 0; i < in->nstyle; i++)
				if (in->style[i].n == v && in->style[i].mine >= 0)
					s->style = in->style[i].mine;
	} else return 0;
	return 1;
}

static int letters_word(In *in, const char *w, int v, int on)
{
	RtfState *s = S;
	Doc *d = in->d;
	if (IS("b")) s->l.flags = (uint16_t)(on ? s->l.flags | L_BOLD : s->l.flags & ~L_BOLD);
	else if (IS("i")) s->l.flags = (uint16_t)(on ? s->l.flags | L_ITALIC : s->l.flags & ~L_ITALIC);
	else if (IS("ul") || IS("uldb") || IS("ulw") || IS("uld") || IS("ulth")) s->l.flags = (uint16_t)(on ? s->l.flags | L_UNDER : s->l.flags & ~L_UNDER);
	else if (IS("ulnone")) s->l.flags &= (uint16_t)~L_UNDER;
	else if (IS("strike") || IS("striked")) s->l.flags = (uint16_t)(on ? s->l.flags | L_STRIKE : s->l.flags & ~L_STRIKE);
	else if (IS("super")) s->l.flags = (uint16_t)((s->l.flags & ~L_SUB) | L_SUP);
	else if (IS("sub")) s->l.flags = (uint16_t)((s->l.flags & ~L_SUP) | L_SUB);
	else if (IS("nosupersub")) s->l.flags &= (uint16_t)~(L_SUP | L_SUB);
	else if (IS("caps")) s->l.flags = (uint16_t)(on ? s->l.flags | L_CAPS : s->l.flags & ~L_CAPS);
	else if (IS("scaps")) s->l.flags = (uint16_t)(on ? s->l.flags | L_SMALL : s->l.flags & ~L_SMALL);
	else if (IS("v")) s->hidden = on;
	else if (IS("revised") || IS("deleted")) s->rev[*w == 'd'].on = on;
	else if (IS("revauth") || IS("revauthdel")) s->rev[w[7] == 'd'].who = v;
	else if (IS("revdttm") || IS("revdttmdel")) s->rev[w[7] == 'd'].when = (uint32_t)v;
	else if (IS("revisions")) d->tracking = 1;
	else if (IS("crauth") || IS("pnrauth") || IS("prauth")) d->lost |= LOST_FORMAT;
	else if (IS("fs")) s->l.size = (uint16_t)(v < 2 ? 24 : v > 1000 ? 1000 : v);
	else if (IS("f")) {
		s->font = v;
		for (int i = 0; i < in->nfont; i++)
			if (in->font[i].n == v)
				look_font(&s->l, in->font[i].name);
	} else if (IS("cf")) s->l.color = color(in, v);
	else if (IS("highlight") || IS("cb") || IS("chcbpat")) s->l.back = color(in, v);
	else return 0;
	return 1;
}

static int para_word(In *in, const char *w, int v)
{
	RtfState *s = S;
	if (IS("ql")) s->s.align = A_START;
	else if (IS("qr")) s->s.align = A_END;
	else if (IS("qc")) s->s.align = A_CENTER;
	else if (IS("qj")) s->s.align = A_JUSTIFY;
	else if (IS("rtlpar")) s->s.rtl = 1;
	else if (IS("ltrpar")) s->s.rtl = 0;
	else if (IS("li") || IS("lin")) s->s.left = v;
	else if (IS("ri") || IS("rin")) s->s.right = v;
	else if (IS("fi")) s->s.first = v;
	else if (IS("sb")) s->s.before = v < 0 ? 0 : v;
	else if (IS("sa")) s->s.after = v < 0 ? 0 : v;
	else if (IS("sl")) s->s.line = v == 0 ? 240 : abs(v), s->s.spacing = v < 0 ? SP_EXACT : v == 0 ? SP_TIMES : SP_LEAST;
	else if (IS("slmult")) s->s.spacing = v && s->s.spacing != SP_EXACT ? SP_TIMES : s->s.spacing;
	else if (IS("keepn")) s->s.keep = 1;
	else if (IS("keep")) s->s.whole = 1;
	else if (IS("pagebb")) s->s.breaks = 1;
	else if (IS("contextualspace")) s->s.tight = 1;
	else if (IS("outlinelevel") && s->dest == D_STYLES) in->outline = v >= 0 && v < 9 ? v + 1 : 0;
	else if (IS("brdrb")) in->side = 1;
	else if (IS("brdrt") || IS("brdrl") || IS("brdrr") || IS("box")) in->side = 2;
	else if (in->side && (IS("brdrs") || IS("brdrth") || IS("brdrdb"))) s->s.rule = in->side == 1 ? 0 : s->s.rule;
	else if (in->side && IS("brdrnone")) s->s.rule = in->side == 1 ? AUTO_COLOR : s->s.rule;
	else if (in->side && IS("brdrcf")) s->s.rule = in->side == 1 && s->s.rule != AUTO_COLOR && color(in, v) != AUTO_COLOR ? color(in, v) : s->s.rule;
	else if (IS("cbpat")) s->s.fill = color(in, v);
	else if (IS("tx")) {
		if (s->s.ntab < MAX_TABS)
			s->s.tab[s->s.ntab++] = (TabStop){v, (uint8_t)(in->sh & 15), (in->sh & 16) != 0};
		in->sh = 0;
	} else if (IS("tqc")) in->sh = (in->sh & 16) | TAB_CENTER;
	else if (IS("tqr")) in->sh = (in->sh & 16) | TAB_RIGHT;
	else if (IS("tqdec")) in->sh = (in->sh & 16) | TAB_DECIMAL;
	else if (IS("tldot")) in->sh |= 16;
	else if (IS("ls")) s->ls = v < 0 ? 0 : v;
	else if (IS("ilvl")) s->s.level = (uint8_t)(v < 0 ? 0 : v > 8 ? 8 : v);
	else return 0;
	return 1;
}

static int table_word(In *in, const char *w, int v)
{
	RtfState *s = S;
	Doc *d = in->d;
	if (IS("trowd")) in->row.ncell = 0, in->row.gaph = 108, in->row.brdr = in->row.brdrw = in->row.brdrcf = 0, in->side = 0, in->row.vm = in->row.sit = 0, in->row.joins[0] = 0, in->row.fills[0] = 0, in->row.high = in->row.head = 0, in->row.align = A_START;
	else if (IS("trgaph")) in->row.gaph = v;
	else if (IS("trleft")) in->row.rowat = v;
	else if (IS("clbrdrt") || IS("clbrdrl") || IS("clbrdrb") || IS("clbrdrr") || IS("trbrdrt") || IS("trbrdrb")) in->row.brdr |= 1, in->side = 0;
	else if (IS("brdrs") || IS("brdrth") || IS("brdrdb")) in->row.brdr |= 2;
	else if (IS("brdrw") && !in->side) in->row.brdrw = in->row.brdrw ? in->row.brdrw : v;
	else if (IS("brdrcf") && !in->side) in->row.brdrcf = in->row.brdrcf ? in->row.brdrcf : v;
	else if (IS("trrh")) in->row.high = abs(v);   /* (less than nothing: just that; ours is always at least that) */
	else if (IS("trhdr")) in->row.head = 1;
	else if (IS("trql") || IS("trqc") || IS("trqr")) in->row.align = w[3] == 'c' ? A_CENTER : w[3] == 'r' ? A_END : A_START;
	else if (IS("clvertalt") || IS("clvertalc") || IS("clvertalb")) in->row.sit = w[8] == 'c' ? 1 : w[8] == 'b' ? 2 : 0;
	else if (IS("clvmgf")) in->row.vm = 1;
	else if (IS("clvmrg")) in->row.vm = 2;
	else if (IS("clcbpat")) in->row.fills[in->row.ncell < 63 ? in->row.ncell : 63] = v;
	else if (IS("cellx")) {
		if (in->row.ncell < 63)
			in->row.cellx[in->row.ncell] = v, in->row.joins[in->row.ncell] = in->row.vm, in->row.sits[in->row.ncell] = in->row.sit, in->row.ncell++, in->row.fills[in->row.ncell] = 0;
		in->row.vm = in->row.sit = 0;
	} else if (IS("intbl")) {
		s->intbl = 1;
		if (!in->t[0].tab && in->text == in->root && s->dest == D_TEXT && !in->p)
			in->t[0].tab = tablein_new(d->text[in->root].n), in->t[0].tab->r = 0, in->t[0].col = 0, in->t[0].text = in->root;
	} else if (IS("itap"))
		s->itap = v < 0 ? 0 : v, s->intbl |= v > 1 && in->t[0].tab;
	else if (IS("cell") && in->t[0].tab)
		s->itap = 1, para_end(in), level(in, 0), in->t[0].col++;
	else if (IS("nestcell") && in->t[0].tab && in->text == in->root)
		s->intbl = 1, s->itap = s->itap < 2 ? 2 : s->itap, para_end(in), in->t[in->deep].col++;
	else if (IS("nonesttables")) s->dest = D_SKIP;   /* (for those who know of none) */
	else if (IS("nesttableprops")) in->outer = in->row;
	else if (IS("nestrow") && in->deep) row_end(in, &in->t[in->deep]), in->row = in->outer;
	else if (IS("row") && in->t[0].tab) level(in, 0), row_end(in, in->t);
	else if (IS("lastrow")) { }
	else return 0;
	return 1;
}

static int page_word(Doc *d, const char *w, int v)
{
	if (IS("paperw")) d->page.w = v / 20.0;
	else if (IS("paperh")) d->page.h = v / 20.0;
	else if (IS("margl")) d->page.left = v / 20.0;
	else if (IS("margr")) d->page.right = v / 20.0;
	else if (IS("margt")) d->page.top = abs(v) / 20.0;
	else if (IS("margb")) d->page.bottom = abs(v) / 20.0;
	else if (IS("headery")) d->page.head = v / 20.0;
	else if (IS("footery")) d->page.foot = v / 20.0;
	else if (IS("titlepg")) d->page.other_first = 1;
	else if (IS("facingp")) d->page.other_even = 1;
	else return 0;
	return 1;
}

static void letter_word(In *in, const char *w)   /* (those that are a letter, or a number worked out) */
{
	RtfState *s = S;
	Doc *d = in->d;
	if (IS("emdash")) put(in, "\xe2\x80\x94", 3);
	else if (IS("endash")) put(in, "\xe2\x80\x93", 3);
	else if (IS("bullet")) put(in, "\xe2\x80\xa2", 3);
	else if (IS("lquote")) put(in, "\xe2\x80\x98", 3);
	else if (IS("rquote")) put(in, "\xe2\x80\x99", 3);
	else if (IS("ldblquote")) put(in, "\xe2\x80\x9c", 3);
	else if (IS("rdblquote")) put(in, "\xe2\x80\x9d", 3);
	else if (IS("chftn") && s->dest == D_TEXT && (in->text == BODY || note_with(d, in->text))) {
		Look l = s->l;
		l.field = in->text == BODY ? FIELD_NOTE : FIELD_MARK, l.note = (uint16_t)note_with(d, in->text), l.rev = rev_of(in);
		para_add(para_here(in), OBJECT, 3, doc_look(d, &l));
	} else if (IS("chpgn") && s->dest == D_TEXT) {
		Look l = s->l;
		l.field = FIELD_PAGE, l.rev = rev_of(in);
		para_add(para_here(in), OBJECT, 3, doc_look(d, &l));
	}
}
#undef IS

static void word(In *in, const char *w, int has, int v)
{
	RtfState *s = S;
	int on = !has || v;
	if (group_word(in, w, v))
		return;
	if (s->dest == D_FONTS)
		font_word(in, w, v);
	else if (s->dest == D_COLORS)
		color_word(in, w, v);
	else if (s->dest == D_LISTS || s->dest == D_LEVEL)
		list_word(in, w, v);
	else if (s->dest == D_PICT)
		picture_word(in, w, v);
	else if (s->dest != D_SKIP && s->dest != D_FIELD && !text_word(in, w, v) && !letters_word(in, w, v, on) && !para_word(in, w, v) &&
	         !table_word(in, w, v) && !page_word(in->d, w, v))
		letter_word(in, w);
}

/* the file, and how far we are in it */
typedef struct {
	In *in;
	const char *t;
	size_t n, i;
	int skip, star;                  /* (skip: how many letters stand for the one just said by its number; star: what comes may be left out, if we don't know it) */
	uint32_t high;                   /* (the first half of one said in two) */
} Reader;

static void font_named(In *in)
{
	in->name.p[strcspn(in->name.p, ";")] = 0;
	text_whole(in->font[in->nfont - 1].name, sizeof in->font->name, in->name.p, strlen(in->name.p)), in->name.n = 0;
}

static void letter_by_number(Reader *r, long v)
{
	In *in = r->in;
	uint32_t u = (uint32_t)(v < 0 ? v + 65536 : v);
	char o[5];
	if (u >= 0xd800 && u < 0xdc00)
		r->high = u;
	else {
		if (u >= 0xdc00 && u < 0xe000 && r->high)
			u = 0x10000 + ((r->high - 0xd800) << 10) + (u - 0xdc00);
		r->high = 0;
		if ((u >= 0xd800 && u < 0xe000) || u > 0x10ffff)   /* (half of one, or none there is) */
			u = 0xfffd;
		if (u >= 0xf000 && u <= 0xf0ff)   /* (in a list's own mark, any of them is a bullet) */
			u = S->dest == D_MARK || S->dest == D_LEVEL ? 0x2022 : (uint32_t)symbol_char((int)u, S->l.font);
		put(in, o, utf8_put(u, o));
	}
	r->skip = S->uc % 1000;
}

static void control_word(Reader *r)
{
	In *in = r->in;
	char w[40];
	int k = 0, neg = 0, has = 0;
	long v = 0;
	for (; r->i < r->n && isalpha((unsigned char)r->t[r->i]); r->i++)
		if (k < 39)
			w[k++] = r->t[r->i];
	w[k] = 0;
	if (r->i < r->n && r->t[r->i] == '-')
		neg = 1, r->i++;
	for (; r->i < r->n && isdigit((unsigned char)r->t[r->i]); r->i++)
		has = 1, v = v < 100000000 ? v * 10 + (r->t[r->i] - '0') : v;
	v = neg ? -v : v;
	if (r->i < r->n && r->t[r->i] == ' ')
		r->i++;
	if (r->skip > 0 && strcmp(w, "u")) {
		r->skip--;
		return;
	}
	if (!strcmp(w, "u"))
		letter_by_number(r, v);
	else if (!strcmp(w, "bin")) {
		size_t b = v > 0 && (size_t)v <= r->n - r->i ? (size_t)v : 0;
		if (S->dest == D_PICT)
			in->pict.n = 0, buf_add(&in->pict, r->t + r->i, b), in->bin = 1;
		r->i += b;
	} else {
		static const char *const known[] = {"fldinst", "listtext", "pntext", "shppict", "pn", "listtable", "listoverridetable", "nesttableprops", "revtbl"};
		int ok = !r->star;
		for (size_t q = 0; q < sizeof known / sizeof *known; q++)
			ok |= !strcmp(w, known[q]);
		r->star = 0;
		in->d->lost |= !strcmp(w, "shpinst") || !strcmp(w, "do") ? LOST_DRAWN : 0;
		if (!ok)
			S->dest = D_SKIP;
		else
			word(in, w, has, (int)v);
	}
}

/* the bytes of a run of them together: some letters are two, and the second is written as it is when it's one of ASCII's */
static void coded_bytes(Reader *r)
{
	char b[64];
	size_t k = 0;
	int cp = page_now(r->in), half = 0;
	if (r->skip > 0) {
		r->skip--, r->i += 3;
		return;
	}
	while (r->i + 2 < r->n && r->t[r->i] == '\'' && k + 1 < sizeof b) {
		char x[3] = {r->t[r->i + 1], r->t[r->i + 2], 0};
		b[k++] = (char)strtoul(x, NULL, 16);
		r->i += 3;
		half = !half && first_of_two(cp, (unsigned char)b[k - 1]);
		const char *next = r->t + r->i, *e = r->t + r->n;
		int said = e - next > 1 && *next == '\\' && strchr("\\{}", next[1]) && next[1];
		if (half && (said || (next < e && *next >= '@' && *next < 127 && !strchr("\\{}", *next))))
			b[k++] = next[said], r->i += (size_t)said + 1, half = 0;
		if (k + 2 < sizeof b + half && r->i + 1 < r->n && r->t[r->i] == '\\' && r->t[r->i + 1] == '\'')
			r->i++;
		else
			break;
	}
	if (!k)
		r->i++;
	coded(r->in, b, k);
}

static void control_symbol(Reader *r, char c)
{
	In *in = r->in;
	r->i++;
	if (c == '*')
		r->star = 1;
	else if (c == '~')
		put(in, "\xc2\xa0", 2);
	else if (c == '_')
		put(in, "\xe2\x80\x91", 3);
	else if (c == '\n' || c == '\r')
		word(in, "par", 0, 0);
	else if (c == '\\' || c == '{' || c == '}') {
		if (r->skip > 0)
			r->skip--;
		else
			put(in, &c, 1);
	}
}

static void plain_letters(Reader *r, char c)
{
	In *in = r->in;
	size_t e = r->i;
	if (r->skip > 0) {
		r->skip--, r->i++;
		return;
	}
	if (S->dest == D_COLORS) {
		if (c == ';' && in->ncolor < 512)
			in->color[in->ncolor++] = in->any_rgb ? (uint32_t)in->rgb : AUTO_COLOR, in->rgb = in->any_rgb = 0;
		r->i++;
		return;
	}
	while (e < r->n && r->t[e] != '\\' && r->t[e] != '{' && r->t[e] != '}' && r->t[e] != '\r' && r->t[e] != '\n' && r->t[e])
		e++;
	int plainly = 1;
	for (size_t q = r->i; q < e; q++)
		plainly &= (unsigned char)r->t[q] < 0x80;
	if (plainly)
		put(in, r->t + r->i, (int)(e - r->i));
	else
		coded(in, r->t + r->i, e - r->i);
	if (S->dest == D_FONTS && memchr(r->t + r->i, ';', e - r->i) && in->nfont)
		font_named(in);
	r->i = e;
}

/* what a file may not have said, or said wrongly */
static void page_sound(Sheet *g)
{
	if (g->w < 72 || g->h < 72 || g->w > 4000 || g->h > 4000)
		g->w = 612, g->h = 792;
	if (g->left < 0 || g->right < 0 || g->left + g->right > g->w - 36)
		g->left = g->right = 36;
	if (g->top + g->bottom > g->h - 72)
		g->top = g->bottom = 36;
}

int rtf_load(Doc *d, const char *t, size_t n)
{
	In *in = calloc(1, sizeof *in);
	if (!in)
		abort();
	in->d = d, in->cp = 1252, in->text = BODY;
	text_clear(&d->text[BODY]);
	d->page.left = d->page.right = 90, d->page.top = d->page.bottom = 72, d->page.w = 612, d->page.h = 792;
	S->uc = 1;
	pard(in), plain(in);
	Reader r = {.in = in, .t = t, .n = n};
	int whole = 0;
	while (r.i < n) {
		char c = t[r.i];
		if (c == '{') {
			if (in->n < 255)
				in->st[in->n + 1] = in->st[in->n], in->n++;
			else {
				d->broken = 1;
				break;
			}
			S->into = 0, r.i++, r.skip = 0;
		} else if (c == '}') {
			if (S->dest == D_FONTS && in->name.n && in->nfont)
				font_named(in);
			int root = in->n == 0;
			group_end(in), r.i++, r.skip = 0;
			whole = in->n == 0;
			if (root)
				break;
		} else if (c == '\\') {
			if (++r.i >= n)
				break;
			c = t[r.i];
			if (isalpha((unsigned char)c))
				control_word(&r);
			else if (c == '\'')
				coded_bytes(&r);
			else
				control_symbol(&r, c);
		} else if (c == '\r' || c == '\n' || !c)
			r.i++;
		else
			plain_letters(&r, c);
	}
	d->broken |= !whole;
	while (in->n)
		group_end(in);
	if (in->p)
		para_end(in);
	if (in->root != BODY)
		margin_end(in);
	table_stop(in);
	for (int i = 0; i < LEVELS; i++)
		free(in->t[i].edge);
	for (int i = 0; i < d->nnote; i++)
		note_marked(d, i + 1);
	for (int i = HEADER; i < TEXTS; i++)
		if (!d->text[i].n) {
			Para *p = text_push(&d->text[i]);
			p->look = doc_look(d, &d->style[ST_NORMAL].look);
			p->set = doc_set(d, &(Set){.line = 240, .fill = AUTO_COLOR, .rule = AUTO_COLOR});
		}
	page_sound(&d->page);
	if (!d->text[BODY].n)
		para(in), para_end(in);
	free(in->who), free(in->kind), free(in->font), free(in->name.p), free(in->pict.p), free(in->field.p), free(in->mark.p), free(in);
	return 0;
}

/* ---------- written ---------- */

typedef struct { Buf b; const Doc *d; char (*font)[48]; int nfont; uint32_t *color; int ncolor; int text, deep; } Out;   /* (text: which one is being written; deep: how many tables in cells we're in) */

static int font_of(Out *o, const char *f)
{
	for (int i = 0; i < o->nfont; i++)
		if (!strcmp(o->font[i], f))
			return i;
	if (!(o->font = realloc(o->font, (size_t)(o->nfont + 1) * sizeof *o->font)))
		abort();
	snprintf(o->font[o->nfont], sizeof *o->font, "%s", f);
	return o->nfont++;
}

static int color_of(Out *o, uint32_t c)
{
	if (c == AUTO_COLOR)
		return 0;
	for (int i = 0; i < o->ncolor; i++)
		if (o->color[i] == c)
			return i + 1;
	if (!(o->color = realloc(o->color, (size_t)(o->ncolor + 1) * sizeof *o->color)))
		abort();
	o->color[o->ncolor++] = c;
	return o->ncolor;
}

static void letters(Out *o, const char *s, int n)
{
	int len;
	for (int i = 0; i < n; i += len) {
		uint32_t c = utf8_get(s + i, n - i, &len);
		if (c == '\\' || c == '{' || c == '}')
			buf_putf(&o->b, "\\%c", (int)c);
		else if (c == '\t')
			buf_putf(&o->b, "\\tab ");
		else if (c == '\n')
			buf_putf(&o->b, "\\line ");
		else if (c < 128)
			buf_add(&o->b, s + i, 1);
		else if (c < 0x10000)
			buf_putf(&o->b, "\\u%d?", c > 32767 ? (int)c - 65536 : (int)c);
		else
			buf_putf(&o->b, "\\u%d?\\u%d?", (int)(0xd800 + ((c - 0x10000) >> 10)) - 65536, (int)(0xdc00 + ((c - 0x10000) & 1023)) - 65536);
	}
}

/* the ones who made changes, each once: which of them this one is (0 is nobody known) */
static int who_of(const Doc *d, uint16_t rev)
{
	int n = 1;
	for (int i = 0; i < rev; i++) {
		int first = 1;
		for (int k = 0; k < i && first; k++)
			first = strcmp(d->rev[k].who, d->rev[i].who) != 0;
		if (!strcmp(d->rev[i].who, d->rev[rev - 1].who))
			return n;
		n += first;
	}
	return 0;
}

static void rev_rtf(Out *o, uint16_t rev)
{
	const Revision *r = &o->d->rev[rev - 1];
	const char *del = r->gone ? "del" : "";
	int y, m, day, h, min;
	buf_putf(&o->b, "\\%s\\revauth%s%d", r->gone ? "deleted" : "revised", del, who_of(o->d, rev));
	if (time_said(r->when) && sscanf(r->when, "%d-%d-%dT%d:%d", &y, &m, &day, &h, &min) == 5 && y >= 1900 && y < 2400)
		buf_putf(&o->b, "\\revdttm%s%d", del, (int)((uint32_t)(y - 1900) << 20 | (uint32_t)(m & 15) << 16 | (uint32_t)(day & 31) << 11 | (uint32_t)(h & 31) << 6 | (uint32_t)(min & 63)));
}

static void look_rtf(Out *o, const Look *l)
{
	buf_putf(&o->b, "\\plain\\f%d\\fs%d", font_of(o, l->font), l->size);
	static const struct { unsigned f; const char *w; } k[] = {{L_BOLD, "b"}, {L_ITALIC, "i"}, {L_UNDER, "ul"}, {L_STRIKE, "strike"}, {L_CAPS, "caps"}, {L_SMALL, "scaps"}};
	for (size_t i = 0; i < sizeof k / sizeof *k; i++)
		if (l->flags & k[i].f)
			buf_putf(&o->b, "\\%s", k[i].w);
	if (l->flags & (L_SUP | L_SUB))
		buf_putf(&o->b, l->flags & L_SUP ? "\\super" : "\\sub");
	if (l->color != AUTO_COLOR)
		buf_putf(&o->b, "\\cf%d", color_of(o, l->color));
	if (l->back != AUTO_COLOR)
		buf_putf(&o->b, "\\highlight%d\\chcbpat%d", color_of(o, l->back), color_of(o, l->back));
	if (l->rev)
		rev_rtf(o, l->rev);
	buf_putf(&o->b, " ");
}

static void set_rtf(Out *o, const Set *s)
{
	static const char *const al[] = {"ql", "qc", "qr", "qj"}, *const kind[] = {"", "\\tqc", "\\tqr", "\\tqdec"};
	buf_putf(&o->b, "\\pard\\plain\\s%d%s\\li%d\\ri%d\\fi%d\\sb%d\\sa%d", s->style, s->rtl ? "\\rtlpar" : "", s->left, s->right, s->first, s->before, s->after);
	buf_putf(&o->b, "\\%s", s->rtl && s->align == A_START ? "qr" : s->rtl && s->align == A_END ? "ql" : al[s->align]);
	if (s->spacing != SP_TIMES || s->line != 240)
		buf_putf(&o->b, "\\sl%d\\slmult%d", s->spacing == SP_EXACT ? -s->line : s->line, s->spacing == SP_TIMES);
	for (int i = 0; i < s->ntab; i++)
		buf_putf(&o->b, "%s%s\\tx%d", kind[s->tab[i].kind], s->tab[i].dots ? "\\tldot" : "", s->tab[i].at);
	buf_putf(&o->b, "%s%s%s%s", s->keep ? "\\keepn" : "", s->whole ? "\\keep" : "", s->breaks ? "\\pagebb" : "", s->tight ? "\\contextualspace" : "");
	if (s->rule != AUTO_COLOR)
		buf_putf(&o->b, "\\brdrb\\brdrs\\brdrw15\\brsp20\\brdrcf%d", color_of(o, s->rule));
	if (s->fill != AUTO_COLOR)
		buf_putf(&o->b, "\\cbpat%d", color_of(o, s->fill));
}

static void para_rtf(Out *o, const Para *p, const char *end);
static void note_rtf(Out *o, int note)
{
	const Footnote *k = &o->d->note[note - 1];
	const Text *t = &o->d->text[k->text];
	int was = o->text;
	buf_putf(&o->b, "{\\footnote%s", k->end ? "\\ftnalt" : ""), o->text = k->text;
	for (int i = 0; i < t->n; i++)
		para_rtf(o, &t->p[i], i + 1 < t->n ? "\\par" : "");
	buf_putf(&o->b, "}"), o->text = was;
}

static void para_rtf(Out *o, const Para *p, const char *end)
{
	static const char *const what[] = {"", "PAGE", "NUMPAGES", "DATE", "TIME", "FILENAME", "TITLE"};
	const Doc *d = o->d;
	const Set *s = &d->set[p->set];
	set_rtf(o, s);
	if (p->table && o->text < TEXTS)
		buf_putf(&o->b, "\\intbl\\itap%d", o->deep + 1);
	if (s->list) {
		const ListLevel *v = &d->list[s->list - 1].lv[s->level];
		static const char *const m[] = {"", "1.", "a.", "A.", "i.", "I.", ""};
		buf_putf(&o->b, "\\ls%d\\ilvl%d{\\listtext\\plain ", s->list, s->level);
		if (v->kind == N_BULLET)
			letters(o, v->text, (int)strlen(v->text));
		else
			buf_putf(&o->b, "%s", m[v->kind]);
		buf_putf(&o->b, "\\tab}");
	}
	uint32_t link = 0;
	for (int r = 0, a = 0; r < p->nrun; a = p->run[r++].end) {
		const Look *l = &d->look[p->run[r].look];
		int e = p->run[r].end;
		if (l->field >= FIELD_NOTE && (!l->note || (l->field == FIELD_MARK) != (o->text >= TEXTS)))   /* (a note's own mark, by itself) */
			continue;
		if (l->link != link) {
			if (link)
				buf_putf(&o->b, "}}");
			link = l->link;
			if (link) {
				buf_putf(&o->b, "{\\field{\\*\\fldinst HYPERLINK \""), letters(o, d->word[link], (int)strlen(d->word[link])), buf_putf(&o->b, "\"}{\\fldrslt ");
			}
		}
		if (l->drawn)   /* (a shape: not kept) */
			continue;
		buf_putf(&o->b, "{"), look_rtf(o, l);   /* (each in a group of its own: LibreOffice keeps what follows a bare \\super for a footnote's mark) */
		if ((l->pic || l->field) && !strncmp(p->t + a, OBJECT, 3)) {
			for (int i = a; i < e; i += 3) {
				if (l->field >= FIELD_NOTE) {
					const char *own = d->note[l->note - 1].own;
					*own ? letters(o, own, (int)strlen(own)) : buf_putf(&o->b, "\\chftn ");
					continue;
				}
				if (l->field == FIELD_SUM) {
					const char *t = l->kept ? d->kept[l->kept - 1]->say : "";
					letters(o, t, (int)strlen(t));
					continue;
				}
				if (l->field) {
					buf_putf(&o->b, "{\\field{\\*\\fldinst %s}{\\fldrslt 1}}", what[l->field]);
					continue;
				}
				Pic *k = &d->pic[l->pic - 1];
				static const char hexs[] = "0123456789abcdef";
				int own = !strcmp(k->kind, "png") || !strcmp(k->kind, "jpeg") || !strcmp(k->kind, "emf");   /* (the kinds it has: any other goes as a PNG) */
				size_t n = k->n;
				uint8_t *made = own ? NULL : pic_png(k, &n);
				const uint8_t *data = own ? k->data : made;
				if (!data)
					continue;
				buf_putf(&o->b, "{\\pict\\%sblip\\picw%d\\pich%d\\picwgoal%d\\pichgoal%d\n", own ? k->kind : "png", k->w, k->h, l->pw, l->ph);
				for (size_t q = 0; q < n; q++) {
					char h[3] = {hexs[data[q] >> 4], hexs[data[q] & 15], '\n'};
					buf_add(&o->b, h, q % 64 == 63 ? 3 : 2);
				}
				free(made);
				buf_putf(&o->b, "}");
			}
		} else
			letters(o, p->t + a, e - a);
		buf_putf(&o->b, "}");
		if (l->field == FIELD_NOTE)
			note_rtf(o, l->note);
	}
	if (link)
		buf_putf(&o->b, "}}");
	if (!p->nrun) {
		Look l = d->look[p->look];
		l.rev = 0, look_rtf(o, &l);
	}
	if (p->rev)   /* (its end's own) */
		buf_putf(&o->b, "{"), rev_rtf(o, p->rev), buf_putf(&o->b, "%s}\n", end);
	else
		buf_putf(&o->b, "%s\n", end);
}

static void row_rtf(Out *o, const Table *t, int r)
{
	int at = -t->pad;
	buf_putf(&o->b, "\\trowd\\trgaph%d\\trleft%d", t->pad, at);
	if (t->align == A_CENTER || t->align == A_END)
		buf_putf(&o->b, t->align == A_CENTER ? "\\trqc" : "\\trqr");
	if (t->head && !r)
		buf_putf(&o->b, "\\trhdr");
	if (t->height[r])
		buf_putf(&o->b, "\\trrh%d", t->height[r]);
	for (int c = 0; c < t->cols; c++) {
		const CellLook *k = cell_of(t, r, c);
		if (k->gone == 1)
			continue;
		for (int q = c; q < t->cols && q < c + k->across; q++)
			at += t->width[q];
		if (k->down > 1)
			buf_putf(&o->b, "\\clvmgf");
		if (k->gone == 2)
			buf_putf(&o->b, "\\clvmrg");
		if (k->valign)
			buf_putf(&o->b, k->valign == 1 ? "\\clvertalc" : "\\clvertalb");
		for (int q = 0; t->line && q < 4; q++) {
			buf_putf(&o->b, "\\clbrdr%c\\brdrs\\brdrw%d", "tlbr"[q], t->line * 5 / 2);
			if (t->color)
				buf_putf(&o->b, "\\brdrcf%d", color_of(o, t->color));
		}
		if (k->fill != AUTO_COLOR)
			buf_putf(&o->b, "\\clcbpat%d", color_of(o, k->fill));
		buf_putf(&o->b, "\\cellx%d", at);
	}
	buf_putf(&o->b, "\n");
}

static void part_rtf(Out *o, const Para *p, int a, int b, const char *end)
{
	Para q = para_copy(p);
	q.rev = b < q.n ? 0 : q.rev;
	para_cut(&q, b, q.n), para_cut(&q, 0, a);
	para_rtf(o, &q, end), para_free(&q);
}

/* a table in a cell; where there can't be one, its paragraphs */
static void nest_rtf(Out *o, int text, int flat);

/* a paragraph with the tables that are in it. 1: there are some */
static int cell_rtf(Out *o, const Para *p, const char *end)
{
	const Doc *d = o->d;
	int a = 0, k = cells_from(d, p, 0), some = k >= 0;
	for (; k >= 0; a = k + 3, k = cells_from(d, p, a)) {
		if (k > a)
			part_rtf(o, p, a, k, "\\par");
		nest_rtf(o, d->drawn[d->look[para_look_at(p, k)].drawn - 1]->text, !p->table || o->text >= TEXTS);
	}
	if (!some)
		para_rtf(o, p, end);
	else if (a < p->n || strcmp(end, "\\par"))   /* (a cell ends with a paragraph, always) */
		part_rtf(o, p, a, p->n, end);
	return some;
}

static void nest_rtf(Out *o, int text, int flat)
{
	const Text *b = &o->d->text[text];
	const Table *t = b->n && b->p[0].table ? o->d->table[b->p[0].table - 1] : NULL;
	for (int i = 0; i < b->n && (flat || !t); i++)
		cell_rtf(o, &b->p[i], "\\par");
	if (flat || !t)
		return;
	o->deep++;
	for (int r = 0, i = 0; r < t->rows; r++) {
		for (int c = 0; c < t->cols; c++) {
			int any = 0;
			if (cell_of(t, r, c)->gone == 1)
				continue;
			for (; i < b->n && b->p[i].row == r && b->p[i].col == c; i++, any = 1)
				cell_rtf(o, &b->p[i], i + 1 < b->n && b->p[i + 1].row == r && b->p[i + 1].col == c ? "\\par" : "\\nestcell{\\nonesttables\\par}");
			if (!any)
				buf_putf(&o->b, "\\pard\\intbl\\itap%d\\nestcell{\\nonesttables\\par}\n", o->deep + 1);
		}
		buf_putf(&o->b, "\\pard\\intbl\\itap%d{\\*\\nesttableprops", o->deep + 1), row_rtf(o, t, r), buf_putf(&o->b, "\\nestrow}{\\nonesttables\\par}\n");
	}
	o->deep--;
}

static void text_rtf(Out *o, int text, int from, int to)
{
	const Text *b = &o->d->text[text];
	o->text = text;
	for (int i = from; i < to;) {
		const Para *p = &b->p[i];
		const Table *t = p->table && text < TEXTS ? o->d->table[p->table - 1] : NULL;
		if (!t) {
			cell_rtf(o, p, "\\par"), i++;
			continue;
		}
		int id = p->table, r = p->row, some = 0;
		row_rtf(o, t, r);
		for (int c = 0; c < t->cols; c++) {
			if (cell_of(t, r, c)->gone == 1)
				continue;
			int any = 0;
			for (; i < to && b->p[i].table == id && b->p[i].row == r && b->p[i].col == c; i++) {
				int last = !(i + 1 < to && b->p[i + 1].table == id && b->p[i + 1].row == r && b->p[i + 1].col == c);
				some |= cell_rtf(o, &b->p[i], last ? "\\cell" : "\\par"), any = 1;
			}
			if (!any)
				buf_putf(&o->b, "\\pard\\intbl\\cell\n");
		}
		buf_putf(&o->b, "\\pard\\intbl");
		if (some)   /* (what the rows of a table in it are like was said since) */
			row_rtf(o, t, r);
		buf_putf(&o->b, "\\row\n");
		while (i < to && b->p[i].table == id && b->p[i].row == r)
			i++;
	}
}

static void lists_rtf(Out *o)
{
	static const int nfc[] = {23, 0, 4, 3, 2, 1, 255};
	const Doc *d = o->d;
	if (!d->nlist)
		return;
	buf_putf(&o->b, "{\\*\\listtable");
	for (int i = 0; i < d->nlist; i++) {
		buf_putf(&o->b, "{\\list\\listtemplateid%d", i + 1);
		for (int k = 0; k < 9; k++) {
			const ListLevel *v = &d->list[i].lv[k];
			char at[64] = "";
			int n = 0;
			for (const char *q = v->text; *q; n++)   /* (how many characters, and which of them are numbers) */
				if (*q == '%' && v->kind != N_BULLET && q[1])
					snprintf(at + strlen(at), sizeof at - strlen(at), "\\'%02x", n + 1), q += 2;
				else
					for (q++; ((unsigned char)*q & 0xc0) == 0x80; q++)
						;
			buf_putf(&o->b, "{\\listlevel\\levelnfc%d\\leveljc0\\levelstartat%d\\levelfollow0{\\leveltext\\'%02x", nfc[v->kind], v->from, v->kind == N_NOTHING ? 0 : n);
			for (const char *q = v->text; *q && v->kind != N_NOTHING;)
				if (*q == '%' && v->kind != N_BULLET && q[1])
					buf_putf(&o->b, "\\'%02x", q[1] - '1'), q += 2;
				else {
					int len;
					(void)utf8_get(q, (int)strlen(q), &len);
					letters(o, q, len), q += len;
				}
			buf_putf(&o->b, ";}{\\levelnumbers%s;}\\fi%d\\li%d}", v->kind == N_BULLET ? "" : at, -v->hang, v->left);
		}
		buf_putf(&o->b, "\\listid%d}\n", i + 1);
	}
	buf_putf(&o->b, "}{\\*\\listoverridetable");
	for (int i = 0; i < d->nlist; i++)
		buf_putf(&o->b, "{\\listoverride\\listid%d\\listoverridecount0\\ls%d}", i + 1, i + 1);
	buf_putf(&o->b, "}\n");
}

char *rtf_make(Doc *d, int from, int to, size_t *n)
{
	static const char *const names[] = {"Normal", "Title", "Subtitle", "heading 1", "heading 2", "heading 3", "heading 4", "Quote"};
	Out o = {.d = d}, h = {.d = d};
	const Sheet *g = &d->page;
	(void)font_of(&o, d->style[ST_NORMAL].look.font);
	buf_putf(&o.b, "{\\stylesheet");
	for (int i = 0; i < d->nstyle; i++) {
		buf_putf(&o.b, "{"), set_rtf(&o, &d->style[i].set);
		if (d->style[i].outline)
			buf_putf(&o.b, "\\outlinelevel%d", d->style[i].outline - 1);
		look_rtf(&o, &d->style[i].look), letters(&o, i <= ST_QUOTE ? names[i] : d->style[i].name, (int)strlen(i <= ST_QUOTE ? names[i] : d->style[i].name)), buf_putf(&o.b, ";}\n");
	}
	buf_putf(&o.b, "}");
	lists_rtf(&o);
	if (d->nrev) {
		buf_putf(&o.b, "{\\*\\revtbl{Unknown;}");
		for (int i = 0; i < d->nrev; i++) {
			int first = 1;
			for (int k = 0; k < i && first; k++)
				first = strcmp(d->rev[k].who, d->rev[i].who) != 0;
			if (first)
				buf_putf(&o.b, "{"), letters(&o, d->rev[i].who, (int)strcspn(d->rev[i].who, ";")), buf_putf(&o.b, ";}");
		}
		buf_putf(&o.b, "}\n");
	}
	if (*d->title)
		buf_putf(&o.b, "{\\info{\\title "), letters(&o, d->title, (int)strlen(d->title)), buf_putf(&o.b, "}}");
	buf_putf(&o.b, "\\paperw%.0f\\paperh%.0f\\margl%.0f\\margr%.0f\\margt%.0f\\margb%.0f\\headery%.0f\\footery%.0f%s%s\n", g->w * 20, g->h * 20, g->left * 20, g->right * 20, g->top * 20, g->bottom * 20, g->head * 20, g->foot * 20, g->other_first ? "\\titlepg" : "", g->other_even ? "\\facingp" : "");
	static const char *const by[] = {"ar", "ar", "alc", "auc", "rlc", "ruc", "ar"};
	if (d->tracking)
		buf_putf(&o.b, "\\revisions\n");
	if (d->nnote)
		buf_putf(&o.b, "\\fet2\\ftnbj\\aenddoc\\ftnn%s\\aftnn%s\n", by[d->notes[0]], by[d->notes[1]]);
	for (int i = HEADER; i < TEXTS; i++)
		if (text_filled(d, i) && margin_there(d, i))
			buf_putf(&o.b, "{\\%s%s ", i & 1 ? "header" : "footer", i < FIRST_HEADER ? g->other_even ? "r" : "" : i < EVEN_HEADER ? "f" : "l"), text_rtf(&o, i, 0, d->text[i].n), buf_putf(&o.b, "}\n");
	text_rtf(&o, BODY, from, to);
	/* what comes first is known only now: the fonts and colours there are */
	buf_putf(&h.b, "{\\rtf1\\ansi\\ansicpg1252\\uc1\\deff0{\\fonttbl");
	for (int i = 0; i < o.nfont; i++)
		buf_putf(&h.b, "{\\f%d\\fnil\\fcharset0 ", i), letters(&h, o.font[i], (int)strlen(o.font[i])), buf_putf(&h.b, ";}");
	buf_putf(&h.b, "}\n{\\colortbl ;");
	for (int i = 0; i < o.ncolor; i++)
		buf_putf(&h.b, "\\red%d\\green%d\\blue%d;", (int)(o.color[i] >> 16 & 255), (int)(o.color[i] >> 8 & 255), (int)(o.color[i] & 255));
	buf_putf(&h.b, "}\n");
	buf_add(&h.b, o.b.p, o.b.n), buf_add(&h.b, "}\n", 2);
	free(o.b.p), free(o.font), free(o.color);
	*n = h.b.n;
	return h.b.p;
}
