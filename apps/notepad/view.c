/* Notepad's page: the text laid out in rows (a line wraps at the window's edge when Word Wrap is on), drawn,
 * and edited with the keyboard and the mouse as Windows' edit controls are. Characters' widths are measured
 * once each and kept, so laying out a long file is quick; the text is drawn a word at a time at the places
 * worked out from them. Which row each line starts on is kept per line, and redone only for the lines a change
 * touched. In developer mode: the lines' numbers in a margin (with a mark where the compiler spoke of one, and a
 * wavy line under what it pointed at), the words coloured by the file's language (each line's state, a comment or a
 * string left open, kept per line and worked out again from the first line a change touched), the caret's line
 * lit, and a new line indented as the one before it. */
#define _GNU_SOURCE
#include "notepad.h"
#include "clip.h"
#include "proof.h"

#include <X11/keysym.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <ctype.h>
#include <stdio.h>
#include <wctype.h>

#define MARGIN 4
#define SB UI_SCROLL_W
#define VSB(v) ((v)->flat ? 0 : SB)   /* (the upright bar's room: none on a sticky note, scrolled by the wheel) */
#define LEFT(v) (MARGIN + (v)->gw)    /* (from the inside edge to the text: the margin, and the numbers' room) */
#define MAX_LEX 20000                 /* (a line longer than this isn't coloured) */
#define MAX_RUNS 512

struct View {
	Widget *w;
	Doc *doc;
	BFont *f;
	int lh, tab_w, wrap;
	int16_t *adv;              /* (each character's width, for those below U+10000; -1: not measured yet) */
	int *nrows, ncap;          /* (each line's rows: -1 not counted yet) */
	int *rowpre, pre_ok;       /* (the row each line starts on) */
	/* the rows of the line asked about last (a wrapped line's starts), kept until something changes */
	size_t *rc;
	int rc_n, rc_cap, rc_line, rc_w, rc_ok;
	unsigned rc_ver;
	int total_rows, max_w;
	UiBar vbar, hbar;
	int vbar_on, hbar_on, bar_held;   /* (bar_held: 1 the upright one, 2 the sideways one) */
	int dragging, clicks;
	Time last_click;
	int last_cx, last_cy;
	size_t word_a, word_b;     /* (a double-click's word: dragging selects whole words from it) */
	int caret_on;
	void (*on_change)(View *v);
	void (*on_zoom)(View *v, int steps);
	void (*on_menu)(View *v, int x_root, int y_root);
	int flat;                  /* (Sticky Notes': its own paper, no sunken edge) */
	RGB paper;
	/* developer mode */
	int dev, gw;               /* (gw: the numbers' margin, 0 outside it) */
	BFont *fb, *fi;            /* (bold and italic: keywords, comments; NULL: the plain font) */
	int mono;                  /* (a font whose letters are all one width: bold and italic drawn at the same places) */
	int *lstate, lvalid;       /* (the colouring's state at each line's start: the first lvalid of them known) */
	int syn_line, syn_n, syn_lang;   /* (the line coloured last, kept until the text changes) */
	unsigned syn_ver;
	SynRun syn[MAX_RUNS];
};

static View *pasting;   /* (the view a paste is coming to) */

/* ---------- measuring ---------- */

static int char_w(View *v, unsigned cp)
{
	if (cp < 0x10000 && v->adv[cp] >= 0)
		return v->adv[cp];
	char s[8];
	int n = 0;
	if (cp < 0x80)
		s[n++] = (char)cp;
	else if (cp < 0x800)
		s[n++] = (char)(0xc0 | cp >> 6), s[n++] = (char)(0x80 | (cp & 0x3f));
	else if (cp < 0x10000)
		s[n++] = (char)(0xe0 | cp >> 12), s[n++] = (char)(0x80 | (cp >> 6 & 0x3f)), s[n++] = (char)(0x80 | (cp & 0x3f));
	else
		s[n++] = (char)(0xf0 | cp >> 18), s[n++] = (char)(0x80 | (cp >> 12 & 0x3f)), s[n++] = (char)(0x80 | (cp >> 6 & 0x3f)),
		s[n++] = (char)(0x80 | (cp & 0x3f));
	int w = cp < 0x20 ? 0 : font_width(v->f, s, n);
	if (cp >= 0x300 && cp < 0x370)
		w = 0;   /* (combining marks: on the letter before) */
	if (cp < 0x10000)
		v->adv[cp] = (int16_t)w;
	return w;
}

/* a character's width at x (a tab: to the next stop) */
static int width_at(View *v, unsigned cp, int x)
{
	if (cp == '\t')
		return v->tab_w - x % v->tab_w;
	return char_w(v, cp);
}

static int text_w(View *v)   /* (the width rows wrap at) */
{
	int w = v->w->w - 2 * MARGIN - v->gw - VSB(v) - 4;
	return w > 40 ? w : 40;
}

/* a line's rows: each one's start (up to max of them); how many */
static int line_rows(View *v, int line, size_t *starts, int max)
{
	Text *t = v->doc->text;
	size_t a = text_line_start(t, line), e = text_line_end(t, line);
	if (starts && max > 0)
		starts[0] = a;
	if (!v->wrap)
		return 1;
	int n = 1, x = 0, limit = text_w(v);
	size_t p = a, row = a, brk = 0;   /* (brk: just after the row's last space, where it may break) */
	unsigned prev = 0;
	while (p < e) {
		size_t np;
		unsigned cp = text_char(t, p, &np);
		if (p > row && font_break_between(prev, cp))   /* (between Chinese/Japanese characters too) */
			brk = p;
		prev = cp;
		int cw = width_at(v, cp, x);
		if (x + cw > limit && p > row) {
			size_t at = brk > row ? brk : p;
			if (starts && n < max)
				starts[n] = at;
			n++;
			row = at, brk = 0, x = 0;
			p = at;
			prev = 0;
			continue;
		}
		x += cw;
		if (cp == ' ' || cp == '\t')
			brk = np;
		p = np;
	}
	return n;
}

/* a line's rows, each one's start: worked out once, then kept (a very long line has very many) */
static int rows_of(View *v, int line, const size_t **starts)
{
	Text *t = v->doc->text;
	if (!v->rc_ok || v->rc_line != line || v->rc_ver != text_version(t) || v->rc_w != text_w(v)) {
		int n = line_rows(v, line, v->rc, v->rc_cap);
		if (n > v->rc_cap) {   /* (more than there was room for: again, with room) */
			size_t *r = realloc(v->rc, sizeof *r * (size_t)(n + 16));
			if (r) {
				v->rc = r, v->rc_cap = n + 16;
				n = line_rows(v, line, v->rc, v->rc_cap);
			} else
				n = v->rc_cap;
		}
		if (!v->rc_cap) {   /* (no memory at all: the line as one row) */
			static size_t one;
			one = text_line_start(t, line);
			*starts = &one;
			return 1;
		}
		v->rc_n = n, v->rc_line = line, v->rc_ver = text_version(t), v->rc_w = text_w(v), v->rc_ok = 1;
	}
	*starts = v->rc;
	return v->rc_n;
}

static void rows_reset(View *v)
{
	int n = v->doc ? text_lines(v->doc->text) : 1;
	if (n > v->ncap) {
		int cap = n + 1024;
		int *a = realloc(v->nrows, sizeof *a * (size_t)cap), *b = a ? realloc(v->rowpre, sizeof *b * (size_t)(cap + 1)) : NULL;
		if (a)
			v->nrows = a;
		if (b)
			v->rowpre = b;
		int *c = a && b ? realloc(v->lstate, sizeof *c * (size_t)(cap + 1)) : NULL;
		if (c)
			v->lstate = c;
		if (!a || !b || !c)
			return;
		v->ncap = cap;
	}
	for (int i = 0; i < n; i++)
		v->nrows[i] = -1;
	v->pre_ok = 0;
	v->rc_ok = 0;
	v->max_w = 0;
	v->lvalid = 0;
	v->syn_line = -1;
}

/* (lines changed: their counts shifted with them, and counted again) */
static void text_changed(void *arg, int line, int removed, int added)
{
	View *v = arg;
	int n = text_lines(v->doc->text);
	if (v->lvalid > line + 1)   /* (the lines after it may be coloured otherwise now) */
		v->lvalid = line + 1;
	v->syn_line = -1;
	Doc *d = v->doc;   /* (the compiler's marks move with their lines) */
	for (int i = 0; i < d->nmarks; i++) {
		if (removed < 0)
			break;
		if (d->marks[i].line >= line + removed)
			d->marks[i].line += added - removed;
		else if (d->marks[i].line > line)
			d->marks[i].line = line + (added > 0 ? added - 1 : 0);
	}
	if (removed < 0 || n > v->ncap) {
		rows_reset(v);
		return;
	}
	int old_n = n - added + removed;
	memmove(v->nrows + line + added, v->nrows + line + removed, sizeof *v->nrows * (size_t)(old_n - line - removed));
	for (int i = line; i < line + added; i++)
		v->nrows[i] = -1;
	v->pre_ok = 0;
}

static void prefix(View *v)
{
	if (v->pre_ok)
		return;
	int n = text_lines(v->doc->text), r = 0;
	if (n > v->ncap)   /* (no memory for them all: the lines there's room for) */
		n = v->ncap;
	for (int i = 0; i < n; i++) {
		if (v->nrows[i] < 0)
			v->nrows[i] = line_rows(v, i, NULL, 0);
		v->rowpre[i] = r;
		r += v->nrows[i];
	}
	v->rowpre[n] = r;
	v->total_rows = r;
	v->pre_ok = 1;
}

/* a row's line, and which of its rows it is */
static int row_line(View *v, int row, int *sub)
{
	prefix(v);
	int n = text_lines(v->doc->text), lo = 0, hi = n - 1;
	while (lo < hi) {
		int mid = (lo + hi + 1) / 2;
		if (v->rowpre[mid] <= row)
			lo = mid;
		else
			hi = mid - 1;
	}
	*sub = row - v->rowpre[lo];
	return lo;
}

/* a row's text: a..b (b before the line's end, or the next row's start) */
static void row_span(View *v, int line, int sub, size_t *a, size_t *b)
{
	const size_t *st;
	int n = rows_of(v, line, &st);
	if (sub >= n)
		sub = n - 1;
	*a = st[sub];
	*b = sub + 1 < n ? st[sub + 1] : text_line_end(v->doc->text, line);
}

/* x of pos in its row starting at a */
static int x_in_row(View *v, size_t a, size_t pos)
{
	Text *t = v->doc->text;
	int x = 0;
	for (size_t p = a; p < pos;) {
		size_t np;
		unsigned cp = text_char(t, p, &np);
		x += width_at(v, cp, x);
		p = np;
	}
	return x;
}

/* the character boundary nearest x in the row a..b */
static size_t pos_in_row(View *v, size_t a, size_t b, int x)
{
	Text *t = v->doc->text;
	int cx = 0;
	for (size_t p = a; p < b;) {
		size_t np;
		unsigned cp = text_char(t, p, &np);
		int cw = width_at(v, cp, cx);
		if (x < cx + cw / 2)
			return p;
		cx += cw;
		p = np;
	}
	return b;
}

/* where pos is: its row (of all), and x */
static int pos_row(View *v, size_t pos, int *x)
{
	Text *t = v->doc->text;
	int line = text_line_of(t, pos);
	prefix(v);
	const size_t *st;
	int n = rows_of(v, line, &st), lo = 0, hi = n - 1;
	while (lo < hi) {   /* (the last row that starts at or before pos) */
		int mid = (lo + hi + 1) / 2;
		if (st[mid] <= pos)
			lo = mid;
		else
			hi = mid - 1;
	}
	int sub = lo;
	if (x)
		*x = x_in_row(v, st[sub], pos);
	return v->rowpre[line] + sub;
}

static int vis_rows(View *v)
{
	int h = v->w->h - 4 - (v->hbar_on ? SB : 0);
	return h / v->lh > 0 ? h / v->lh : 1;
}

/* the bars: whether each is needed, and their ranges */
static void bars(View *v)
{
	prefix(v);
	int vis_w = v->w->w - 4 - 2 * MARGIN - v->gw;
	v->hbar_on = !v->wrap && v->max_w > vis_w - SB;
	v->vbar_on = 1;   /* (always there, as Notepad's) */
	v->vbar.owner = v->hbar.owner = v->w;
	v->vbar.total = v->total_rows + vis_rows(v) - 1;   /* (the last line can scroll to the top) */
	v->vbar.vis = vis_rows(v);
	v->vbar.line = 1;
	v->vbar.first = v->doc->top;
	ui_bar_clamp(&v->vbar);
	v->doc->top = v->vbar.first;
	v->hbar.total = v->max_w + 2 * MARGIN + 40;
	v->hbar.vis = vis_w - SB;
	v->hbar.line = 20;
	v->hbar.first = v->doc->hscroll;
	if (!v->hbar_on)
		v->hbar.first = 0;
	ui_bar_clamp(&v->hbar);
	v->doc->hscroll = v->hbar.first;
}

/* the caret brought into view */
static void show_caret(View *v)
{
	int x, row = pos_row(v, v->doc->caret, &x);
	int vis = vis_rows(v);
	if (row < v->doc->top)
		v->doc->top = row;
	else if (row >= v->doc->top + vis)
		v->doc->top = row - vis + 1;
	if (!v->wrap) {
		int vw = v->w->w - 4 - 2 * MARGIN - v->gw - VSB(v) - 2;
		if (x < v->doc->hscroll)
			v->doc->hscroll = x - vw / 4 > 0 ? x - vw / 4 : 0;
		else if (x > v->doc->hscroll + vw)
			v->doc->hscroll = x - vw * 3 / 4;
		if (x > v->max_w)
			v->max_w = x;
	}
}

/* ---------- drawing ---------- */

/* a..b of a row whose start is at screen x ox, starting rx into it: a word at a time, each at its place (the
   widths kept and the font's own drawing then agree word by word). Only the words between v0 and v1 of the row are
   drawn (what's in view: a line of millions of characters costs no more than its visible part to draw) */
static int draw_run(View *v, Surface *s, BFont *f, size_t a, size_t b, int ox, int rx, int y, RGB fg, int v0, int v1)
{
	Text *t = v->doc->text;
	char buf[1024];
	int n = 0, x = rx, wx = rx;
	for (size_t p = a; p < b;) {
		size_t np;
		unsigned cp = text_char(t, p, &np);
		int cw = width_at(v, cp, x);
		if (cp == ' ' || cp == '\t' || n + (int)(np - p) >= (int)sizeof buf) {
			if (n && x >= v0)
				font_draw(f, s, ox + wx, y, fg, buf, n);
			n = 0;
			wx = x;
			if (wx > v1)
				return -1;   /* (past the right edge: nothing more shows) */
			if (cp == ' ' || cp == '\t') {
				x += cw, wx = x;
				p = np;
				continue;
			}
		}
		if (cp >= 0x20 && cp != 0x7f)   /* (control characters: nothing shown) */
			for (size_t k = p; k < np; k++)
				buf[n++] = text_at(t, k);
		x += cw;
		p = np;
	}
	if (n && x >= v0)
		font_draw(f, s, ox + wx, y, fg, buf, n);
	return x;
}

/* ---------- developer mode: colours, numbers, marks ---------- */

/* the numbers' margin: a mark's room, then the widest number's */
static void gutter(View *v)
{
	int gw = 0;
	if (v->dev && v->doc && v->f) {
		int digits = 1;
		for (int n = text_lines(v->doc->text); n >= 10; n /= 10)
			digits++;
		if (digits < 3)
			digits = 3;
		gw = 14 + digits * char_w(v, '0') + 8;
	}
	if (gw != v->gw) {
		v->gw = gw;
		if (v->wrap && v->doc)
			rows_reset(v);
	}
}

static int coloured(View *v)
{
	return v->dev && v->doc && syn_has(v->doc->lang);
}

/* a line's runs of styles (its state at the start worked out first, from the last line known) */
static int line_runs(View *v, int line, const SynRun **runs)
{
	Text *t = v->doc->text;
	int lang = v->doc->lang;
	if (v->syn_line == line && v->syn_ver == text_version(t) && v->syn_lang == lang) {
		*runs = v->syn;
		return v->syn_n;
	}
	if (v->syn_lang != lang)
		v->lvalid = 0, v->syn_lang = lang;
	if (line >= v->ncap) {   /* (no room kept for its state: plain) */
		v->syn[0] = (SynRun){0, SY_TEXT};
		*runs = v->syn;
		return 1;
	}
	if (v->lvalid == 0)
		v->lstate[0] = 0, v->lvalid = 1;
	int n = 0;
	for (int l = v->lvalid - 1 < line ? v->lvalid - 1 : line; l <= line; l++) {
		size_t a = text_line_start(t, l), e = text_line_end(t, l);
		int st = v->lstate[l], end = st;
		if (e - a <= MAX_LEX) {
			char *s = text_get(t, a, e);
			if (s) {
				end = syn_line(lang, s, (int)(e - a), st, v->syn, MAX_RUNS, &n);
				free(s);
			}
		} else {
			v->syn[0] = (SynRun){0, SY_TEXT};
			n = 1;
		}
		if (l + 1 < v->ncap + 1 && l + 1 >= v->lvalid) {
			v->lstate[l + 1] = end;
			v->lvalid = l + 2;
		}
	}
	v->syn_line = line, v->syn_ver = text_version(t), v->syn_n = n;
	*runs = v->syn;
	return n;
}

static BFont *style_font(View *v, int bold, int italic)
{
	if (!v->mono)   /* (other widths than the plain font's: drawn plain, at the places worked out) */
		return v->f;
	if (bold && v->fb)
		return v->fb;
	if (italic && v->fi)
		return v->fi;
	return v->f;
}

/* where a compiler's column falls in a line: its characters counted, tabs to the next of every 8 (GCC counts so) */
static size_t col_pos(View *v, int line, int col)
{
	Text *t = v->doc->text;
	size_t p = text_line_start(t, line), e = text_line_end(t, line);
	int c = 1;
	while (p < e && c < col) {
		size_t np;
		unsigned cp = text_char(t, p, &np);
		c = cp == '\t' ? ((c - 1) / 8 + 1) * 8 + 1 : c + 1;
		p = np;
	}
	return p;
}

static RGB mark_colour(int kind, int dark)
{
	if (dark)
		return kind == MARK_ERROR ? (RGB){255, 96, 96} : kind == MARK_WARNING ? (RGB){240, 180, 32} : (RGB){96, 176, 255};
	return kind == MARK_ERROR ? (RGB){208, 0, 0} : kind == MARK_WARNING ? (RGB){224, 160, 0} : (RGB){0, 96, 192};
}

/* a dot in the margin: 7 across, outlined a shade darker */
static void mark_dot(Pixmap pm, int x, int y, RGB c)
{
	static const int w[7] = {3, 5, 7, 7, 7, 5, 3};
	RGB dk = {(unsigned char)(c.r * 5 / 8), (unsigned char)(c.g * 5 / 8), (unsigned char)(c.b * 5 / 8)};
	for (int i = 0; i < 7; i++)
		fill(pm, x + (7 - w[i]) / 2, y + i, w[i], 1, dk);
	for (int i = 1; i < 6; i++)
		fill(pm, x + (7 - w[i]) / 2 + 1, y + i, w[i] - 2, 1, c);
}

/* ---------- spelling and grammar ---------- */

/* the words checked in developer mode: Markdown's, but not its code, addresses and tags; the other languages' comments,
   for spelling alone (a comment's lines aren't whole sentences) */
static int proof_wanted(View *v, int line, size_t at, int kind)
{
	if (!v->dev || v->doc->lang == LANG_TEXT)
		return 1;
	const SynRun *r;
	if (!syn_has(v->doc->lang) || v->doc->lang == LANG_INI)
		return 0;
	int n = line_runs(v, line, &r), style = SY_TEXT, off = (int)(at - text_line_start(v->doc->text, line));
	for (int i = 0; i < n && r[i].at <= off; i++)
		style = r[i].style;
	if (v->doc->lang == LANG_MARKDOWN)
		return style == SY_TEXT || style == SY_HEADING || style == SY_STRONG || style == SY_EMPH || style == SY_LINK || style == SY_QUOTE;
	return style == SY_COMMENT && kind == PROOF_SPELL;
}

/* the paragraph a line's in: the lines round it with none empty between (text wrapped by hand is read whole), or the
   line itself when that's very long */
#define MAX_PARA 8000
static void paragraph(View *v, int line, size_t *a, size_t *b)
{
	Text *t = v->doc->text;
	int l0 = line, l1 = line, n = text_lines(t);
	*a = text_line_start(t, line), *b = text_line_end(t, line);
	if (*a == *b || (v->dev && v->doc->lang != LANG_TEXT && v->doc->lang != LANG_MARKDOWN))
		return;
	while (l0 > 0 && text_line_end(t, l0 - 1) > text_line_start(t, l0 - 1) && *b - text_line_start(t, l0 - 1) < MAX_PARA)
		*a = text_line_start(t, --l0);
	while (l1 + 1 < n && text_line_end(t, l1 + 1) > text_line_start(t, l1 + 1) && text_line_end(t, l1 + 1) - *a < MAX_PARA)
		*b = text_line_end(t, ++l1);
}

/* the wavy lines under a row, a to b of its line, its text at x0 */
static void draw_proof(View *v, Pixmap pm, int line, size_t a, size_t b, int x0, int y, int dark, int focused, int again)
{
	static struct { size_t a, b; int n; ProofSpan sp[PROOF_MAX]; } p;   /* (the paragraph the row before was in) */
	Doc *d = v->doc;
	size_t pa, pb;
	if (a == b)
		return;
	paragraph(v, line, &pa, &pb);
	if (pb - pa > MAX_LEX)
		return;
	if (again || p.a != pa || p.b != pb) {
		char *s = text_get(d->text, pa, pb);
		p.a = pa, p.b = pb, p.n = s ? proof_spans(s, (int)(pb - pa), proof_kinds(), p.sp, PROOF_MAX) : 0;
		free(s);
	}
	const ProofSpan *sp = p.sp;
	for (int i = 0; i < p.n; i++) {
		size_t from = pa + (size_t)sp[i].at, to = from + (size_t)sp[i].len;
		if (to <= a || from >= b || !proof_wanted(v, line, from > a ? from : a, sp[i].kind) ||
		    (sp[i].kind == PROOF_SPELL && focused && d->caret == to && d->anchor == to))   /* (still being typed) */
			continue;
		proof_wave(pm, x0 + x_in_row(v, a, from > a ? from : a), x0 + x_in_row(v, a, to < b ? to : b), y + v->lh - 2,
		           proof_colour(sp[i].kind, dark));
	}
}

static char *host_text(void *arg, long pos, long *start, int *at, long *next, int *n)
{
	View *v = arg;
	Text *t = v->doc->text;
	size_t a, b, p = pos < 0 ? 0 : (size_t)pos > text_len(t) ? text_len(t) : (size_t)pos;
	paragraph(v, text_line_of(t, p), &a, &b);
	*start = (long)a, *at = (int)(p - a), *next = b < text_len(t) ? (long)b + 1 : -1;
	*n = b - a > MAX_LEX ? 0 : (int)(b - a);   /* (too long a line to check) */
	return text_get(t, a, a + (size_t)*n);
}

static int host_wanted(void *arg, long start, const ProofSpan *s)
{
	View *v = arg;
	size_t at = (size_t)start + (size_t)s->at;
	return proof_wanted(v, text_line_of(v->doc->text, at), at, s->kind);
}

static void host_show(void *arg, long start, int at, int len)
{
	view_select(arg, (size_t)(start + at), (size_t)(start + at + len));
}

static long host_replace(void *arg, long start, int at, int len, const char *with)
{
	host_show(arg, start, at, len);
	view_replace(arg, with, strlen(with));
	return (long)strlen(with) - len;
}

static long host_caret(void *arg)
{
	View *v = arg;
	return (long)(v->doc->anchor < v->doc->caret ? v->doc->anchor : v->doc->caret);
}

void view_proof(View *v, ProofHost *h)
{
	*h = (ProofHost){.owner = v->w->win, .arg = v, .text = host_text, .wanted = host_wanted, .show = host_show,
	                 .replace = host_replace, .caret = host_caret};
}

static void draw(Widget *w, Surface *s)
{
	View *v = w->data;
	Doc *d = v->doc;
	Pixmap pm = s->pm;
	RGB colours[NTC];   /* (the scheme's; a sticky note's, the desktop's on its own paper) */
	theme_get(v->flat ? THEME_DEFAULT : theme_current(), colours);
	const RGB *tc = colours;
	RGB away = v->flat ? C_FACE : theme_select_away(tc);
	int dark = theme_dark(tc);
	fill(pm, w->x, w->y, w->w, w->h, v->flat ? v->paper : tc[TC_BACK]);
	if (!v->flat)
		bevel(pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	if (!d || !v->f)
		return;
	gutter(v);
	bars(v);
	Text *t = d->text;
	int ix = w->x + 2, iy = w->y + 2, iw = w->w - 4 - VSB(v), ih = w->h - 4 - (v->hbar_on ? SB : 0);
	size_t s0 = d->anchor < d->caret ? d->anchor : d->caret, s1 = d->anchor < d->caret ? d->caret : d->anchor;
	int vis = vis_rows(v) + 1, focused = w->win->focus == w;
	int asc = font_ascent(v->f), col = coloured(v);
	int caret_line = text_line_of(t, d->caret);
	if (v->gw) {   /* the numbers' margin: not scrolled sideways */
		fill(pm, ix, iy, v->gw - 1, ih, tc[TC_MARGIN]);
		fill(pm, ix + v->gw - 1, iy, 1, ih, theme_edge(tc));
	}
	int proofed = 0;
	draw_clip(s, ix + v->gw, iy, iw - v->gw, ih);
	for (int r = 0; r < vis; r++) {
		int row = d->top + r;
		if (row >= v->total_rows)
			break;
		int sub, line = row_line(v, row, &sub);
		size_t a, b;
		row_span(v, line, sub, &a, &b);
		int x0 = ix + LEFT(v) - d->hscroll, y = iy + r * v->lh;
		if (v->dev && line == caret_line)   /* (the caret's line, lit) */
			fill(pm, ix + v->gw, y, iw - v->gw, v->lh, tc[TC_CURLINE]);
		/* the selection's part of this row: drawn behind */
		size_t sa = s0 > a ? s0 : a, sb = s1 < b ? s1 : b;
		int row_end_selected = s0 <= b && s1 > b;   /* (its line break selected: a little more) */
		if (sa < sb || (row_end_selected && sa <= b)) {
			int xa = x_in_row(v, a, sa < sb ? sa : b), xb = x_in_row(v, a, sa < sb ? sb : b);
			if (row_end_selected && b == text_line_end(t, line))
				xb += char_w(v, ' ') / 2 + 2;
			fill(pm, x0 + xa, y, xb - xa, v->lh, focused ? tc[TC_SELECT] : away);
		}
		/* the text: before, in, after the selection, each run of a style in its colour */
		int ty = y + asc;
		int v0 = d->hscroll - MARGIN, v1 = d->hscroll + iw;   /* (the part of the row in view) */
		if (col) {
			const SynRun *runs;
			int nr = line_runs(v, line, &runs), k = 0, x = 0;
			size_t ls = text_line_start(t, line), p = a;
			while (p < b && x >= 0) {
				while (k + 1 < nr && ls + (size_t)runs[k + 1].at <= p)
					k++;
				size_t q = k + 1 < nr && ls + (size_t)runs[k + 1].at < b ? ls + (size_t)runs[k + 1].at : b;
				int in_sel = p >= sa && p < sb;
				if (!in_sel && sa < sb && sa > p && sa < q)
					q = sa;
				if (in_sel && sb < q)
					q = sb;
				RGB c;
				int bold, italic;
				syn_style(tc, runs[k].style, &c, &bold, &italic);
				if (in_sel && focused)
					c = tc[TC_SELTEXT];
				x = draw_run(v, s, style_font(v, bold, italic), p, q, x0, x, ty, c, v0, v1);
				p = q;
			}
		} else if (sa < sb) {
			draw_run(v, s, v->f, a, sa, x0, 0, ty, tc[TC_TEXT], v0, v1);
			draw_run(v, s, v->f, sa, sb, x0, x_in_row(v, a, sa), ty, focused ? tc[TC_SELTEXT] : tc[TC_TEXT], v0, v1);
			draw_run(v, s, v->f, sb, b, x0, x_in_row(v, a, sb), ty, tc[TC_TEXT], v0, v1);
		} else
			draw_run(v, s, v->f, a, b, x0, 0, ty, tc[TC_TEXT], v0, v1);
		/* the compiler's marks: a wavy line under the word it pointed at */
		for (int m = 0; v->dev && m < d->nmarks; m++) {
			if (d->marks[m].line != line || d->marks[m].col <= 0 || d->marks[m].kind == MARK_NOTE)
				continue;
			size_t ma = col_pos(v, line, d->marks[m].col), mb = ma, np;
			unsigned cp = mb < text_line_end(t, line) ? text_char(t, mb, &np) : 0;
			if (cp == '_' || (cp < 0x80 && isalnum((int)cp)) || cp >= 0x80) {
				while (mb < text_line_end(t, line)) {
					cp = text_char(t, mb, &np);
					if (!(cp == '_' || (cp < 0x80 && isalnum((int)cp)) || cp >= 0x80))
						break;
					mb = np;
				}
			} else if (cp)
				mb = np;
			if (ma >= b || mb <= a)
				continue;
			if (ma < a)
				ma = a;
			if (mb > b)
				mb = b;
			int xa = x_in_row(v, a, ma), xb = x_in_row(v, a, mb);
			proof_wave(pm, x0 + xa, x0 + (xb > xa ? xb : xa + char_w(v, ' ')), y + v->lh - 2, mark_colour(d->marks[m].kind, dark));
		}
		if (proof_kinds())
			draw_proof(v, pm, line, a, b, x0, y, dark, focused, !proofed++);
		if (!v->wrap) {   /* (the widest line seen: the sideways bar's range) */
			int lw = x_in_row(v, a, b);
			if (lw > v->max_w)
				v->max_w = lw;
		}
	}
	if (focused && v->caret_on && s0 == s1) {
		int cx, crow = pos_row(v, d->caret, &cx);
		if (crow >= d->top && crow < d->top + vis)
			fill(pm, ix + LEFT(v) - d->hscroll + cx, iy + (crow - d->top) * v->lh, 1, v->lh, tc[TC_TEXT]);
	}
	draw_unclip(s);
	if (v->gw) {   /* the numbers, and the marks beside them */
		BFont *f = v->f;
		draw_clip(s, ix, iy, v->gw, ih);
		for (int r = 0; r < vis; r++) {
			int row = d->top + r, sub;
			if (row >= v->total_rows)
				break;
			int line = row_line(v, row, &sub);
			if (sub)
				continue;
			int y = iy + r * v->lh;
			char num[16];
			int n = snprintf(num, sizeof num, "%d", line + 1), nw = font_width(f, num, n);
			font_draw(f, s, ix + v->gw - 7 - nw, y + asc, line == caret_line ? tc[TC_TEXT] : tc[TC_LINENO], num, n);
			int worst = -1;
			for (int m = 0; m < d->nmarks; m++)
				if (d->marks[m].line == line && (worst < 0 || d->marks[m].kind < worst))
					worst = d->marks[m].kind;
			if (worst >= 0)
				mark_dot(pm, ix + 3, y + (v->lh - 7) / 2, mark_colour(worst, dark));
		}
		draw_unclip(s);
	}
	if (!v->flat)
		ui_scrollbar(pm, w->x + w->w - 2 - SB, w->y + 2, w->h - 4 - (v->hbar_on ? SB : 0), v->vbar.first, v->vbar.vis,
		             v->vbar.total);
	if (v->hbar_on)
		ui_hscrollbar(pm, w->x + 2, w->y + w->h - 2 - SB, w->w - 4 - SB, v->hbar.first, v->hbar.vis, v->hbar.total);
	if (v->hbar_on)   /* (the corner between them) */
		fill(pm, w->x + w->w - 2 - SB, w->y + w->h - 2 - SB, SB, SB, C_FACE);
}

/* ---------- the caret blinking ---------- */

static void blink(void *arg)
{
	View *v = arg;
	if (v->w->win->focus != v->w) {
		v->caret_on = 0;
		return;
	}
	v->caret_on = !v->caret_on;
	ui_damage(v->w);
	ui_timer(530, blink, v);
}

static void caret_restart(View *v)
{
	v->caret_on = 1;
	ui_timer_cancel(blink, v);
	ui_timer(530, blink, v);
}

static void changed(View *v, int moved_only)
{
	if (moved_only)
		text_break_typing(v->doc->text);
	v->doc->goal_x = -1;
	show_caret(v);
	caret_restart(v);
	ui_damage(v->w);
	if (v->on_change)
		v->on_change(v);
}

/* ---------- editing ---------- */

void view_select(View *v, size_t anchor, size_t caret)
{
	size_t len = text_len(v->doc->text);
	v->doc->anchor = anchor > len ? len : anchor;
	v->doc->caret = caret > len ? len : caret;
	changed(v, 1);
}

void view_replace(View *v, const char *s, size_t n)
{
	Doc *d = v->doc;
	size_t a = d->anchor < d->caret ? d->anchor : d->caret, b = d->anchor < d->caret ? d->caret : d->anchor;
	text_replace(d->text, a, b, s, n, 0);
	d->caret = d->anchor = a + n;
	changed(v, 0);
}

static void type(View *v, const char *s, size_t n)
{
	Doc *d = v->doc;
	size_t a = d->anchor < d->caret ? d->anchor : d->caret, b = d->anchor < d->caret ? d->caret : d->anchor;
	text_replace(d->text, a, b, s, n, a == b);
	d->caret = d->anchor = a + n;
	changed(v, 0);
}

void view_copy(View *v)
{
	Doc *d = v->doc;
	size_t a = d->anchor < d->caret ? d->anchor : d->caret, b = d->anchor < d->caret ? d->caret : d->anchor;
	if (a == b)
		return;
	char *s = text_get(d->text, a, b);
	if (s)
		clip_set_text(s);
	free(s);
}

void view_cut(View *v)
{
	if (v->doc->anchor == v->doc->caret)
		return;
	view_copy(v);
	view_replace(v, "", 0);
}

void view_delete(View *v)
{
	if (v->doc->anchor != v->doc->caret)
		view_replace(v, "", 0);
}

static void pasted(const char *s, size_t len)
{
	View *v = pasting;
	pasting = NULL;
	if (!v || !s)
		return;
	char *o = malloc(len + 1);   /* (Windows' and old Macs' line ends: ours) */
	if (!o)
		return;
	size_t n = 0;
	for (size_t i = 0; i < len; i++) {
		if (s[i] == '\r') {
			o[n++] = '\n';
			if (i + 1 < len && s[i + 1] == '\n')
				i++;
		} else if (s[i])
			o[n++] = s[i];
	}
	view_replace(v, o, n);
	free(o);
}

void view_paste(View *v)
{
	pasting = v;
	if (clip_paste_text(pasted) < 0)
		pasting = NULL;
}

void view_select_all(View *v)
{
	view_select(v, 0, text_len(v->doc->text));
}

void view_undo(View *v)
{
	size_t a, b;
	if (text_undo(v->doc->text, &a, &b)) {
		v->doc->anchor = a, v->doc->caret = b;
		changed(v, 0);
	}
}

void view_redo(View *v)
{
	size_t a, b;
	if (text_redo(v->doc->text, &a, &b)) {
		v->doc->anchor = a, v->doc->caret = b;
		changed(v, 0);
	}
}

void view_goto_line(View *v, int line)
{
	size_t p = text_line_start(v->doc->text, line);
	view_select(v, p, p);
	int vis = vis_rows(v), row = pos_row(v, p, NULL);   /* (the line near the top third, as Notepad puts it) */
	v->doc->top = row - vis / 3 > 0 ? row - vis / 3 : 0;
	ui_damage(v->w);
}

int view_column(View *v)
{
	Text *t = v->doc->text;
	size_t start = text_line_start(t, text_line_of(t, v->doc->caret));
	return 1 + (int)text_count(t, start, v->doc->caret);
}

/* ---------- the keyboard ---------- */

static int word_char(unsigned c) { return c == '_' || iswalnum((wint_t)c); }

/* Ctrl+Left and Ctrl+Right: to a word's start (a line's end and start are stops too) */
static size_t word_left(Text *t, size_t p)
{
	size_t nx;
	if (p > 0 && text_char(t, text_prev(t, p), &nx) == '\n')
		return text_prev(t, p);
	while (p > 0) {
		unsigned c = text_char(t, text_prev(t, p), &nx);
		if (word_char(c) || c == '\n')
			break;
		p = text_prev(t, p);
	}
	while (p > 0 && word_char(text_char(t, text_prev(t, p), &nx)))
		p = text_prev(t, p);
	return p;
}

static size_t word_right(Text *t, size_t p)
{
	size_t len = text_len(t), np;
	if (p < len && text_char(t, p, &np) == '\n')
		return np;
	while (p < len && word_char(text_char(t, p, &np)))
		p = np;
	while (p < len) {
		unsigned c = text_char(t, p, &np);
		if (word_char(c) || c == '\n')
			break;
		p = np;
	}
	return p;
}

/* Up and Down: a row up or down, at the column they started at */
static size_t vertical(View *v, size_t from, int rows)
{
	Doc *d = v->doc;
	int x, row = pos_row(v, from, &x);
	if (d->goal_x < 0)
		d->goal_x = x;
	int to = row + rows;
	if (to < 0)
		return 0;
	if (to >= v->total_rows)
		return text_len(d->text);
	int sub, line = row_line(v, to, &sub);
	size_t a, b;
	row_span(v, line, sub, &a, &b);
	size_t p = pos_in_row(v, a, b, d->goal_x);
	/* (a wrapped row's end is the next row's start: kept on this row) */
	if (p == b && b != text_line_end(d->text, line) && b > a)
		p = text_prev(d->text, b);
	return p;
}

/* Enter in developer mode: the new line indented as this one, and one step more after a { (a : in Python); a
   Markdown list's next item begun (an empty one ends the list) */
static void newline_indented(View *v)
{
	Doc *d = v->doc;
	Text *t = d->text;
	size_t p = d->anchor < d->caret ? d->anchor : d->caret;
	int line = text_line_of(t, p);
	size_t ls = text_line_start(t, line), q = ls;
	while (q < p && q - ls < 200 && (text_at(t, q) == ' ' || text_at(t, q) == '\t'))
		q++;
	char buf[256];
	size_t n = 0;
	buf[n++] = '\n';
	int spaces = 0, tabs = 0;
	for (size_t k = ls; k < q; k++) {
		buf[n++] = text_at(t, k);
		spaces |= buf[n - 1] == ' ', tabs |= buf[n - 1] == '\t';
	}
	size_t k = p;
	while (k > ls && (text_at(t, k - 1) == ' ' || text_at(t, k - 1) == '\t'))
		k--;
	char last = k > ls ? text_at(t, k - 1) : 0;
	int lang = d->lang;
	if ((last == '{' && lang != LANG_PYTHON && lang != LANG_MARKDOWN && lang != LANG_INI && lang != LANG_TEXT) || (last == ':' && lang == LANG_PYTHON)) {
		if ((spaces && !tabs) || (lang == LANG_PYTHON && !tabs)) {   /* (Python's four spaces, as PEP 8 has them) */
			memcpy(buf + n, "    ", 4);
			n += 4;
		} else
			buf[n++] = '\t';
	}
	if (lang == LANG_MARKDOWN && q + 1 < text_len(t) && strchr("-*+", text_at(t, q)) && text_at(t, q + 1) == ' ') {
		if (q + 2 >= p && p == text_line_end(t, line)) {   /* (an empty item: the list ends there) */
			d->anchor = ls, d->caret = p;
			view_replace(v, "", 0);
			return;
		}
		buf[n++] = text_at(t, q), buf[n++] = ' ';
	}
	view_replace(v, buf, n);
}

static int on_text(Widget *w, KeySym sym, const char *chars, int n, unsigned state)
{
	View *v = w->data;
	Doc *d = v->doc;
	if (!d)
		return 0;
	Text *t = d->text;
	int ctrl = state & ControlMask, shift = state & ShiftMask;
	size_t len = text_len(t), p = d->caret, nx;
	int moved = 1, keep_goal = 0;
	switch (sym) {
	case XK_Left: case XK_KP_Left:
		if (!shift && d->anchor != d->caret)
			p = d->anchor < d->caret ? d->anchor : d->caret;
		else
			p = ctrl ? word_left(t, p) : text_prev(t, p);
		break;
	case XK_Right: case XK_KP_Right:
		if (!shift && d->anchor != d->caret)
			p = d->anchor > d->caret ? d->anchor : d->caret;
		else if (ctrl)
			p = word_right(t, p);
		else if (p < len)
			text_char(t, p, &p);
		break;
	case XK_Up: case XK_KP_Up:
		p = vertical(v, p, -1), keep_goal = 1;
		break;
	case XK_Down: case XK_KP_Down:
		p = vertical(v, p, 1), keep_goal = 1;
		break;
	case XK_Prior: case XK_KP_Prior:
		d->top -= vis_rows(v) - 1;
		if (d->top < 0)
			d->top = 0;
		p = vertical(v, p, -(vis_rows(v) - 1)), keep_goal = 1;
		break;
	case XK_Next: case XK_KP_Next:
		d->top += vis_rows(v) - 1;
		p = vertical(v, p, vis_rows(v) - 1), keep_goal = 1;
		break;
	case XK_Home: case XK_KP_Home:
		if (ctrl)
			p = 0;
		else {
			int sub, x;
			int row = pos_row(v, p, &x);
			int line = row_line(v, row, &sub);
			size_t a, b;
			row_span(v, line, sub, &a, &b);
			p = a;
		}
		break;
	case XK_End: case XK_KP_End:
		if (ctrl)
			p = len;
		else {
			int sub, x;
			int row = pos_row(v, p, &x);
			int line = row_line(v, row, &sub);
			size_t a, b;
			row_span(v, line, sub, &a, &b);
			p = b;
			if (b != text_line_end(t, line) && b > a)   /* (a wrapped row: before its last character) */
				p = text_prev(t, b);
		}
		break;
	default:
		moved = 0;
	}
	if (moved) {
		d->caret = p;
		if (!shift)
			d->anchor = p;
		int g = d->goal_x;
		changed(v, 1);
		if (keep_goal)
			d->goal_x = g;
		return 1;
	}
	if (ctrl && !(state & Mod1Mask)) {   /* (Ctrl+Backspace, Ctrl+Delete: a word) */
		if (sym == XK_BackSpace || sym == XK_Delete) {
			if (d->anchor == d->caret) {
				if (sym == XK_BackSpace)
					d->anchor = word_left(t, p);
				else
					d->anchor = word_right(t, p);
			}
			view_replace(v, "", 0);
			return 1;
		}
		return 0;   /* (the window's shortcuts) */
	}
	switch (sym) {
	case XK_BackSpace:
		if (d->anchor == d->caret && p > 0)
			d->anchor = text_prev(t, p);
		view_replace(v, "", 0);
		return 1;
	case XK_Delete: case XK_KP_Delete:
		if (d->anchor == d->caret && p < len)
			text_char(t, p, &nx), d->anchor = nx;
		view_replace(v, "", 0);
		return 1;
	case XK_Return: case XK_KP_Enter:
		if (v->dev)
			newline_indented(v);
		else
			type(v, "\n", 1);
		return 1;
	case XK_Tab: case XK_ISO_Left_Tab:
		type(v, "\t", 1);
		return 1;
	case XK_Escape:
		return 0;
	}
	if (n > 0 && (unsigned char)chars[0] >= 0x20 && chars[0] != 0x7f && !(state & Mod1Mask)) {
		if (v->dev && n == 1 && chars[0] == '}' && d->anchor == d->caret) {   /* (a } alone on its line: a step back) */
			size_t ls = text_line_start(t, text_line_of(t, p)), k = ls;
			while (k < p && (text_at(t, k) == ' ' || text_at(t, k) == '\t'))
				k++;
			if (k == p && p > ls) {   /* (a tab back, or up to four spaces) */
				size_t back = 0;
				if (text_at(t, p - 1) == '\t')
					back = 1;
				else
					while (back < 4 && p - back > ls && text_at(t, p - back - 1) == ' ')
						back++;
				d->anchor = p - back;
			}
		}
		type(v, chars, (size_t)n);
		return 1;
	}
	return 0;
}

/* ---------- the mouse ---------- */

static size_t pos_at(View *v, int mx, int my)
{
	Widget *w = v->w;
	int r = (my - w->y - 2) / v->lh;
	if (my < w->y + 2)
		r = -1;
	int row = v->doc->top + r;
	if (row < 0)
		return 0;
	prefix(v);
	if (row >= v->total_rows)
		return text_len(v->doc->text);
	int sub, line = row_line(v, row, &sub);
	size_t a, b;
	row_span(v, line, sub, &a, &b);
	size_t p = pos_in_row(v, a, b, mx - w->x - 2 - LEFT(v) + v->doc->hscroll);
	if (p == b && b != text_line_end(v->doc->text, line) && b > a)
		p = text_prev(v->doc->text, b);
	return p;
}

static void word_at(View *v, size_t p, size_t *a, size_t *b)
{
	Text *t = v->doc->text;
	size_t len = text_len(t), np;
	*a = *b = p;
	unsigned c = p < len ? text_char(t, p, &np) : 0;
	int kind = word_char(c) ? 1 : c == ' ' || c == '\t' ? 2 : 0;
	if (!kind) {
		if (p < len && c != '\n')
			*b = np;
		return;
	}
	while (*a > 0) {
		unsigned k = text_char(t, text_prev(t, *a), &np);
		if ((kind == 1 && !word_char(k)) || (kind == 2 && k != ' ' && k != '\t'))
			break;
		*a = text_prev(t, *a);
	}
	while (*b < len) {
		unsigned k = text_char(t, *b, &np);
		if ((kind == 1 && !word_char(k)) || (kind == 2 && k != ' ' && k != '\t'))
			break;
		*b = np;
	}
}

static void drag_to(View *v, int mx, int my)
{
	Doc *d = v->doc;
	size_t p = pos_at(v, mx, my);
	if (v->clicks == 2) {   /* (whole words) */
		size_t a, b;
		word_at(v, p, &a, &b);
		if (p < v->word_a)
			d->anchor = v->word_b, d->caret = a;
		else
			d->anchor = v->word_a, d->caret = b > v->word_b ? b : v->word_b;
	} else if (v->clicks == 3) {   /* (whole lines) */
		Text *t = d->text;
		int l = text_line_of(t, p);
		if (p < v->word_a)
			d->anchor = v->word_b, d->caret = text_line_start(t, l);
		else
			d->anchor = v->word_a, d->caret = l + 1 < text_lines(t) ? text_line_start(t, l + 1) : text_len(t);
	} else
		d->caret = p;
	changed(v, 1);
}

void view_point(View *v, int x, int y)
{
	Doc *d = v->doc;
	size_t p = pos_at(v, x, y), a = d->anchor < d->caret ? d->anchor : d->caret, b = d->anchor < d->caret ? d->caret : d->anchor;
	if (a == b || p < a || p > b)
		view_select(v, p, p);
}

void view_on_menu(View *v, void (*cb)(View *v, int x_root, int y_root)) { v->on_menu = cb; }

static void autoscroll(void *arg)
{
	View *v = arg;
	if (!v->dragging)
		return;
	Window r, c;
	int rx, ry, x, y;
	unsigned m;
	if (!XQueryPointer(ui_display(), v->w->win->xwin, &r, &c, &rx, &ry, &x, &y, &m))
		return;
	x = dlx(x), y = dlx(y);
	Widget *w = v->w;
	if (y < w->y || y >= w->y + w->h - (v->hbar_on ? SB : 0) || x < w->x || x >= w->x + w->w - VSB(v)) {
		if (y < w->y && v->doc->top > 0)
			v->doc->top--;
		else if (y >= w->y + w->h)
			v->doc->top++;
		drag_to(v, x, y);
	}
	ui_timer(50, autoscroll, v);
}

static int event(Widget *w, XEvent *e)
{
	View *v = w->data;
	Doc *d = v->doc;
	if (!d)
		return 1;
	if (e->type == ButtonPress) {
		XButtonEvent *b = &e->xbutton;
		if (b->button == Button4 || b->button == Button5 || b->button == 6 || b->button == 7) {
			int dir = b->button == Button4 || b->button == 6 ? -1 : 1;
			if (b->state & ControlMask) {
				if (v->on_zoom)
					v->on_zoom(v, -dir);
				return 1;
			}
			if (b->button >= 6 || (b->state & ShiftMask))
				d->hscroll += dir * 40;
			else
				d->top += dir * 3;
			ui_damage(w);
			return 1;
		}
		if (b->button == Button3 && v->on_menu && b->x < w->x + w->w - VSB(v)) {
			view_point(v, b->x, b->y);
			v->on_menu(v, b->x_root, b->y_root);
		}
		if (b->button != Button1)
			return 1;
		if (!v->flat && b->x >= w->x + w->w - 2 - SB) {
			v->bar_held = 1;
			ui_bar_press(&v->vbar, b->y - w->y - 2, w->h - 4 - (v->hbar_on ? SB : 0));
			return 1;
		}
		if (v->hbar_on && b->y >= w->y + w->h - 2 - SB) {
			v->bar_held = 2;
			ui_bar_press(&v->hbar, b->x - w->x - 2, w->w - 4 - SB);
			return 1;
		}
		int in_gutter = v->gw && b->x < w->x + 2 + v->gw;   /* (on the numbers: the whole line, as Geany's) */
		size_t p = pos_at(v, in_gutter ? w->x + 2 + LEFT(v) - v->doc->hscroll : b->x, b->y);
		int again = b->time - v->last_click < 500 && abs(b->x - v->last_cx) < 4 && abs(b->y - v->last_cy) < 4;
		v->clicks = in_gutter ? 3 : again ? v->clicks % 3 + 1 : 1;
		v->last_click = b->time, v->last_cx = b->x, v->last_cy = b->y;
		if (v->clicks == 2)
			word_at(v, p, &v->word_a, &v->word_b);
		else if (v->clicks == 3) {
			Text *t = d->text;
			int l = text_line_of(t, p);
			v->word_a = text_line_start(t, l);
			v->word_b = l + 1 < text_lines(t) ? text_line_start(t, l + 1) : text_len(t);
		}
		if (v->clicks >= 2) {
			d->anchor = v->word_a, d->caret = v->word_b;
			changed(v, 1);
		} else {
			d->caret = p;
			if (!(b->state & ShiftMask))
				d->anchor = p;
			changed(v, 1);
		}
		v->dragging = 1;
		ui_timer_cancel(autoscroll, v);   /* (one at a time) */
		ui_timer(50, autoscroll, v);
		return 1;
	}
	if (e->type == MotionNotify) {
		if (v->bar_held) {
			if (v->bar_held == 1)
				ui_bar_motion(&v->vbar, e->xmotion.y - w->y - 2);
			else
				ui_bar_motion(&v->hbar, e->xmotion.x - w->x - 2);
			d->top = v->vbar.first, d->hscroll = v->hbar.first;
			return 1;
		}
		if (v->dragging)
			drag_to(v, e->xmotion.x, e->xmotion.y);
		return 1;
	}
	if (e->type == ButtonRelease) {
		if (v->bar_held) {
			ui_bar_release(v->bar_held == 1 ? &v->vbar : &v->hbar);
			v->bar_held = 0;
		}
		v->dragging = 0;
		return 1;
	}
	return 1;
}

/* (the bars scroll by themselves while held: their position read back as it's drawn) */
static void sync_bars(View *v)
{
	if (v->bar_held == 1 || v->vbar.held)
		v->doc->top = v->vbar.first;
	if (v->bar_held == 2 || v->hbar.held)
		v->doc->hscroll = v->hbar.first;
}

static void draw_synced(Widget *w, Surface *s)
{
	View *v = w->data;
	if (v->doc)
		sync_bars(v);
	draw(w, s);
}

/* ---------- making one ---------- */

View *view_new(UiWindow *uw)
{
	View *v = calloc(1, sizeof *v);
	if (!v)
		return NULL;
	v->adv = malloc(sizeof *v->adv * 0x10000);
	if (!v->adv) {
		free(v);
		return NULL;
	}
	v->w = ui_add(uw, UI_CUSTOM, 0, 0, 10, 10, "");
	v->w->data = v;
	v->w->draw = draw_synced;
	v->w->event = event;
	v->w->on_text = on_text;
	v->w->keep_ltr = 1;   /* (the page reads left to right, as it was typed, in a window laid out right to left) */
	v->lh = 14;
	return v;
}

void view_set_paper(View *v, RGB paper)
{
	v->flat = 1;
	v->paper = paper;
	view_redraw(v);
}

/* (its window closing: nothing of it runs after) */
void view_free(View *v)
{
	if (!v)
		return;
	ui_timer_cancel(blink, v);
	ui_timer_cancel(autoscroll, v);
	if (pasting == v)
		pasting = NULL;
	if (v->doc)
		text_watch(v->doc->text, NULL, NULL);
	free(v->adv);
	free(v->nrows);
	free(v->rowpre);
	free(v->lstate);
	free(v->rc);
	free(v);
}

Widget *view_widget(View *v) { return v->w; }
Doc *view_doc(View *v) { return v->doc; }

void view_set_doc(View *v, Doc *d)
{
	if (v->doc)
		text_watch(v->doc->text, NULL, NULL);
	v->doc = d;
	if (!d)
		return;
	text_watch(d->text, text_changed, v);
	rows_reset(v);
	ui_damage(v->w);
}

void view_set_font(View *v, BFont *f)
{
	v->f = f;
	v->lh = font_height(f);
	memset(v->adv, -1, sizeof *v->adv * 0x10000);
	v->mono = char_w(v, 'i') == char_w(v, 'M') && char_w(v, 'l') == char_w(v, 'W');
	v->gw = 0;
	gutter(v);
	v->tab_w = char_w(v, ' ') * 8;
	if (v->tab_w < 8)
		v->tab_w = 8;
	if (v->doc) {
		rows_reset(v);
		show_caret(v);
	}
	ui_damage(v->w);
}

void view_set_wrap(View *v, int on)
{
	v->wrap = on;
	if (v->doc) {
		v->doc->hscroll = 0;
		rows_reset(v);
		show_caret(v);
	}
	ui_damage(v->w);
}

void view_layout(View *v, int x, int y, int w, int h)
{
	int rewrap = v->wrap && w != v->w->w;
	v->w->x = x, v->w->y = y, v->w->w = w, v->w->h = h;
	if (rewrap && v->doc)
		rows_reset(v);
}

void view_on_change(View *v, void (*cb)(View *v)) { v->on_change = cb; }
void view_on_zoom(View *v, void (*cb)(View *v, int steps)) { v->on_zoom = cb; }
void view_redraw(View *v) { ui_damage(v->w); }

void view_set_styles(View *v, BFont *bold, BFont *italic)
{
	v->fb = bold, v->fi = italic;
	ui_damage(v->w);
}

void view_set_dev(View *v, int on)
{
	v->dev = on;
	gutter(v);
	if (v->doc) {
		rows_reset(v);
		show_caret(v);
	}
	ui_damage(v->w);
}

void view_recolor(View *v)
{
	v->lvalid = 0;
	v->syn_line = -1;
	ui_damage(v->w);
}

/* to a compiler's line and column (col counted as GCC counts it: tabs to the next of every 8; 0: the line's start) */
void view_goto_line_col(View *v, int line, int col)
{
	Text *t = v->doc->text;
	if (line >= text_lines(t))
		line = text_lines(t) - 1;
	if (line < 0)
		line = 0;
	view_goto_line(v, line);
	if (col > 1) {
		size_t p = col_pos(v, line, col);
		view_select(v, p, p);
	}
}
