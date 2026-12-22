/* deskpad-wordpad: WordPad. A word processor for letters and notes: text in any font and size, bold, italic,
 * underlined and coloured, paragraphs set left, centred or right, bulleted lists; saved as Rich Text (which Word
 * and LibreOffice read) or as plain text. The document is doc.c's, the files rtf.c's; this lays the text out in
 * lines, draws it, and edits it.
 *
 *   deskpad-wordpad [FILE]
 */
#define _GNU_SOURCE
#include "recent.h"
#include "browse.h"
#include "clip.h"
#include "config.h"
#include "draw.h"
#include "font.h"
#include "i18n.h"
#include "proof.h"
#include "ui.h"
#include "wordpad.h"

#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <fontconfig/fontconfig.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum { BAR_H = 20, FMT_Y = 22, FMT_H = 28, TOP = FMT_Y + FMT_H + 2, STATUS_H = 20, MARGIN = 14, BULLET_W = 22 };

static UiWindow *win;
static Widget *menubar, *font_c, *size_c, *color_c, *strip, *view, *status;
static Doc doc;
static char path[PATH_MAX];
static int as_text;                  /* the file is plain text (saved as it was opened) */

static int caret, anchor;            /* the selection runs between them */
static int cur_style;                /* what's typed next is in */
static int goal_x = -1;              /* (the column Up and Down keep to) */
static int typing_at = -1;           /* (where the last typed character went: the next joins its undo) */
static int blink = 1, dragging;
static UiBar bar;

/* a line of the layout: its characters (the new line that ends a paragraph isn't among them), where it is */
typedef struct { int start, end, x, y, w, asc, h, first, para; } Line;
static Line *lines;
static int nlines, lines_cap, laid_w = -1, total_h;

static char families[400][64];
static int nfamilies;
static const int point_sizes[] = {8, 9, 10, 11, 12, 14, 16, 18, 20, 22, 24, 26, 28, 36, 48, 72};
enum { NSIZES = sizeof point_sizes / sizeof *point_sizes };
static const uint32_t colours[16] = {0x000000, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080, 0x008080, 0xc0c0c0,
                                     0x808080, 0xff0000, 0x00ff00, 0xffff00, 0x0000ff, 0xff00ff, 0x00ffff, 0xffffff};

/* ----- fonts ----- */

static struct { int style; BFont *f; } fonts[128];
static int nfonts;

static BFont *font_of(int style)
{
	for (int i = 0; i < nfonts; i++)
		if (fonts[i].style == style)
			return fonts[i].f;
	const Style *s = &doc.styles[style < doc.nstyles ? style : 0];
	char pat[256];
	snprintf(pat, sizeof pat, "%s,Liberation Serif,DejaVu Serif:pixelsize=%d%s%s", s->family, (s->size * 96 + 36) / 72,
	         s->flags & S_BOLD ? ":bold" : "", s->flags & S_ITALIC ? ":italic" : "");
	BFont *f = font_open(ui_display(), pat);
	if (!f)
		return ui_font(0);
	if (nfonts == (int)(sizeof fonts / sizeof *fonts)) {   /* (full: the oldest goes) */
		font_close(fonts[0].f);
		memmove(fonts, fonts + 1, (sizeof fonts / sizeof *fonts - 1) * sizeof *fonts);
		nfonts--;
	}
	fonts[nfonts].style = style, fonts[nfonts++].f = f;
	return f;
}

static void forget_fonts(void)   /* (another document: its styles' numbers mean other things) */
{
	for (int i = 0; i < nfonts; i++)
		font_close(fonts[i].f);
	nfonts = 0;
}

/* ----- the layout ----- */

/* the characters from a to b as UTF-8 (a tab: four spaces), while they're in one style; how many were taken */
static int run_text(int a, int b, char *out, size_t n, int *len)
{
	int i = a, st = doc.ch[a].style;
	size_t o = 0;
	for (; i < b && doc.ch[i].style == st && o + 8 < n; i++) {
		if (doc.ch[i].cp == '\t')
			memcpy(out + o, "    ", 4), o += 4;
		else
			o += (size_t)utf8_put(doc.ch[i].cp, out + o);
	}
	*len = (int)o;
	return i - a;
}

static int span_w(int a, int b)
{
	char t[2048];
	int w = 0, len;
	while (a < b) {
		int st = doc.ch[a].style, k = run_text(a, b, t, sizeof t, &len);
		w += font_width(font_of(st), t, len);
		a += k;
	}
	return w;
}

static void add_line(Line l)
{
	if (nlines == lines_cap) {
		lines_cap = lines_cap ? lines_cap * 2 : 256;
		lines = realloc(lines, (size_t)lines_cap * sizeof *lines);
		if (!lines)
			abort();
	}
	lines[nlines++] = l;
}

/* a paragraph (it begins at ps, its new line is at pe) broken into lines that fit `width`, added to `lines`;
 * y: where its first line goes, and then where the next paragraph's does */
static void lay_paragraph(int ps, int pe, int width, int *y)
{
	int para = doc.ch[pe].para, indent = para & P_BULLET ? BULLET_W : 0, room = width - 2 * MARGIN - indent;
	if (room < 40)
		room = 40;
	int at = ps, first = 1;
	do {
		/* as many words as fit, each measured once and added to what's before it; a word longer than the line is
		   cut where it must be (and looked at five hundred characters at a time, not to measure all of a very
		   long one for each of its lines) */
		int end = at, w = 0;
		while (end < pe) {
			int next = end;
			while (next < pe && doc.ch[next].cp != ' ' && next - end < 500)
				next++;
			while (next < pe && doc.ch[next].cp == ' ')
				next++;
			int nw = w + span_w(end, next);
			if (nw > room && end > at)
				break;
			if (nw > room) {
				next = at + 1;
				while (next < pe && span_w(at, next + 1) <= room)
					next++;
				end = next;
				break;
			}
			end = next, w = nw;
		}
		Line l = {.start = at, .end = end, .y = *y, .first = first, .para = para};
		/* (as tall as its tallest font; an empty one, its new line's) */
		for (int i = at, st = -1; i < end || i == at; i++) {
			if (doc.ch[i].style == st)
				continue;
			BFont *f = font_of(st = doc.ch[i].style);
			if (font_ascent(f) > l.asc)
				l.asc = font_ascent(f);
			if (font_height(f) - font_ascent(f) > l.h)
				l.h = font_height(f) - font_ascent(f);
		}
		l.h += l.asc + 2;
		int last = end;   /* (the spaces a line ends on don't count when it's centred or set right) */
		while (last > at && doc.ch[last - 1].cp == ' ')
			last--;
		int align = para & P_ALIGN, shown = span_w(at, last);
		l.w = last == end ? shown : span_w(at, end);
		l.x = MARGIN + indent + (align == P_CENTER ? (room - shown) / 2 : align == P_RIGHT ? room - shown : 0);
		add_line(l);
		*y += l.h;
		at = end, first = 0;
	} while (at < pe);
}

static int para_end(int pos)
{
	while (doc.ch[pos].cp != '\n')
		pos++;
	return pos;
}

/* what was changed since the lines were laid out: from dirty_lo (-1: nothing) to dirty_hi, as the document is now,
 * which is dirty_delta characters longer than it was */
static int dirty_lo = -1, dirty_hi, dirty_delta;

/* the whole document broken into lines that fit `width` */
static void lay_out(int width)
{
	nlines = 0;
	int y = MARGIN;
	for (int ps = 0, pe; ps < doc.n; ps = pe + 1)
		lay_paragraph(ps, pe = para_end(ps), width, &y);
	total_h = y + MARGIN;
	laid_w = width;
	dirty_lo = -1;
}

static void stale(void)
{
	laid_w = -1;
}

static int line_of(int pos);

/* The lines put right after a change, without laying the whole document out again (which, at every letter typed
 * into a long one, is felt): the paragraphs the change touched are broken into lines anew; the lines before them
 * stand, and those after are the same lines further along, moved by as much as the text and the page grew. */
static void lay_out_changed(int width)
{
	static Line *made;
	static int made_cap;
	if (laid_w == width && dirty_lo < 0)
		return;   /* (they're right as they are) */
	if (laid_w != width || !nlines) {
		lay_out(width);
		return;
	}
	int k0 = line_of(dirty_lo);   /* (the change's beginning is where it was: before it nothing moved) */
	while (k0 > 0 && !lines[k0].first)
		k0--;
	int ps = lines[k0].start, stop = ps, pe;
	do   /* (through the paragraph the change ends in: to a new line that's past it, or the document's last) */
		stop = (pe = para_end(stop)) + 1;
	while (pe < dirty_hi && stop < doc.n);
	int k1 = nlines;   /* the first line that stands after: it began at `stop`, less what the text grew by */
	if (stop < doc.n) {
		k1 = line_of(stop - dirty_delta);
		if (k1 <= k0 || lines[k1].start != stop - dirty_delta || !lines[k1].first) {
			lay_out(width);
			return;
		}
	}
	/* the new lines, made aside, then put between the two lots that stand */
	Line *all = lines;
	int nall = nlines, all_cap = lines_cap, y = lines[k0].y;
	lines = made, nlines = 0, lines_cap = made_cap;
	for (int at = ps; at < stop; at = pe + 1)
		lay_paragraph(at, pe = para_end(at), width, &y);
	made = lines, made_cap = lines_cap;
	int nmade = nlines, tail = nall - k1, dy = tail ? y - all[k1].y : 0;
	lines = all, lines_cap = all_cap;
	if (k0 + nmade + tail > lines_cap) {
		lines_cap = (k0 + nmade + tail) * 2;
		lines = realloc(lines, (size_t)lines_cap * sizeof *lines);
		if (!lines)
			abort();
	}
	memmove(lines + k0 + nmade, lines + k1, (size_t)tail * sizeof *lines);
	memcpy(lines + k0, made, (size_t)nmade * sizeof *lines);
	nlines = k0 + nmade + tail;
	for (int k = k0 + nmade; k < nlines; k++)
		lines[k].start += dirty_delta, lines[k].end += dirty_delta, lines[k].y += dy;
	total_h = lines[nlines - 1].y + lines[nlines - 1].h + MARGIN;
	dirty_lo = -1;
}

/* a change to the document, noted so that only what it touched is laid out again */
static void edit(int pos, int del, const Ch *ins, int nins)
{
	if (!doc_replace(&doc, pos, del, ins, nins))
		return;
	if (dirty_lo < 0)
		dirty_lo = pos, dirty_hi = pos + nins, dirty_delta = nins - del;
	else {   /* (another before the lines were seen to: the two as one stretch) */
		dirty_hi = pos + del <= dirty_hi ? dirty_hi + nins - del : pos + nins;
		if (pos < dirty_lo)
			dirty_lo = pos;
		dirty_delta += nins - del;
	}
}

static int line_of(int pos)
{
	int lo = 0, hi = nlines - 1;
	while (lo < hi) {
		int mid = (lo + hi + 1) / 2;
		if (lines[mid].start <= pos)
			lo = mid;
		else
			hi = mid - 1;
	}
	return lo;
}

static int x_of(const Line *l, int pos)
{
	return l->x + span_w(l->start, pos < l->start ? l->start : pos > l->end ? l->end : pos);
}

static int pos_at(const Line *l, int x)
{
	int i = l->start, last = l->x;
	for (; i < l->end; i++) {
		int nx = l->x + span_w(l->start, i + 1);
		if (x < (last + nx) / 2)
			break;
		last = nx;
	}
	/* (a line that runs on to the next ends on its spaces: the caret stays before the last, on this line) */
	if (i == l->end && i > l->start && l->end < doc.n && doc.ch[l->end].cp != '\n')
		i--;
	return i;
}

/* ----- spelling and grammar (common/proof.c): the document's paragraphs as it reads them, in UTF-8 ----- */

static ProofHost proof;

static int para_start(int pos)
{
	while (pos > 0 && doc.ch[pos - 1].cp != '\n')
		pos--;
	return pos;
}

/* the characters from a to b as UTF-8, malloc'd (a tab as it is); *n its bytes */
static char *para_text(int a, int b, int *n)
{
	char *t = malloc((size_t)(b - a) * 4 + 1);
	size_t o = 0;
	for (int i = a; t && i < b; i++)
		o += (size_t)utf8_put(doc.ch[i].cp, t + o);
	if (t)
		t[o] = 0;
	*n = (int)o;
	return t;
}

/* how many characters `bytes` of a paragraph's UTF-8 are, from pos on */
static int chars_in(int pos, int bytes)
{
	char t[4];
	int k = 0;
	while (bytes > 0 && pos + k < doc.n)
		bytes -= utf8_put(doc.ch[pos + k].cp, t), k++;
	return k;
}

/* the mistakes of the paragraph line k is in, as the document's characters; kept while the next lines are its too */
typedef struct { int a, b, kind; } Wrong;
static int wrong_in(int k, const Wrong **out, int again)
{
	static Wrong w[PROOF_MAX];
	static ProofSpan sp[PROOF_MAX];
	static int n, of = -1;
	int ps = para_start(lines[k].start);
	*out = w;
	if (ps == of && !again)
		return n;
	of = ps, n = 0;
	int bytes, pe = para_end(ps), at = ps, was = 0, kind = 0;
	char *t = para_text(ps, pe, &bytes);
	int c = t ? proof_spans(t, bytes, proof_kinds(), sp, PROOF_MAX) : 0;
	for (int i = 0; i < c; i++) {
		if (sp[i].at < was || sp[i].kind != kind)   /* (the grammar's: from the beginning again) */
			at = ps, was = 0, kind = sp[i].kind;
		at += chars_in(at, sp[i].at - was);
		int e = at + chars_in(at, sp[i].len);
		if (sp[i].kind != PROOF_SPELL || caret != e || anchor != e || win->focus != view)   /* (one still being typed) */
			w[n++] = (Wrong){at, e, sp[i].kind};
		was = sp[i].at;
	}
	free(t);
	return n;
}

/* ----- drawing ----- */

static RGB rgb(uint32_t c)
{
	return (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c};
}

static int view_w(void)
{
	return view->w - UI_SCROLL_W - 4;
}

static void show_caret(void);

static void draw(Widget *w, Surface *s)
{
	int vw = view_w(), a = caret < anchor ? caret : anchor, b = caret < anchor ? anchor : caret;
	lay_out_changed(vw);
	bar.vis = w->h - 4, bar.total = total_h, bar.line = 20;
	ui_bar_clamp(&bar);
	fill(s->pm, w->x, w->y, w->w, w->h, C_WINDOW);
	bevel(s->pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	draw_clip(s, w->x + 2, w->y + 2, vw, w->h - 4);
	int ox = w->x + 2, oy = w->y + 2 - bar.first, proofing = proof_kinds(), seen = 0;
	for (int k = 0; k < nlines; k++) {
		const Line *l = &lines[k];
		if (l->y + l->h < bar.first)
			continue;
		if (l->y > bar.first + w->h)
			break;
		if (a < b && b > l->start && a <= l->end) {   /* the part of it that's selected (and a little past its end) */
			int x0 = a <= l->start ? l->x : x_of(l, a), x1 = b > l->end ? x_of(l, l->end) + 6 : x_of(l, b);
			if (x1 > x0)
				fill(s->pm, ox + x0, oy + l->y, x1 - x0, l->h, C_SELECT);
		}
		if (l->first && (l->para & P_BULLET)) {
			BFont *f = font_of(doc.ch[l->start].style);
			int r = font_ascent(f) / 5 < 2 ? 2 : font_ascent(f) / 5;
			XSetForeground(ui_display(), draw_gc(), pixel(C_TEXT));
			darc(s->pm, draw_gc(), ox + l->x - BULLET_W + 6, oy + l->y + l->asc - font_ascent(f) / 3 - r, (unsigned)(2 * r), (unsigned)(2 * r), 0, 360 * 64, 1);
		}
		char t[2048];
		for (int i = l->start, x = l->x, len; i < l->end;) {
			int st = doc.ch[i].style, n = run_text(i, l->end, t, sizeof t, &len);
			/* (a run half in the selection is drawn in its parts, each in its colour) */
			int cut = i < a && a < i + n ? a - i : i < b && b < i + n ? b - i : n;
			if (cut < n)
				n = run_text(i, i + cut, t, sizeof t, &len);
			BFont *f = font_of(st);
			const Style *sy = &doc.styles[st];
			int picked = i >= a && i < b, tw = font_width(f, t, len);
			RGB c = picked ? C_SELTEXT : rgb(sy->color);
			font_draw(f, s, ox + x, oy + l->y + l->asc, c, t, len);
			if (sy->flags & S_UNDER)
				line(s->pm, ox + x, oy + l->y + l->asc + 1, ox + x + tw - 1, oy + l->y + l->asc + 1, c);
			x += tw, i += n;
		}
		if (proofing && l->end > l->start) {
			const Wrong *bad;
			int c = wrong_in(k, &bad, !seen++);
			for (int i = 0; i < c; i++)
				if (bad[i].a < l->end && bad[i].b > l->start)
					proof_wave(s->pm, ox + x_of(l, bad[i].a), ox + x_of(l, bad[i].b), oy + l->y + l->asc + 2,
					           proof_colour(bad[i].kind, C_WINDOW.g < 128));
		}
	}
	if (blink && a == b && win->focus == view) {
		const Line *l = &lines[line_of(caret)];
		int x = x_of(l, caret);
		fill(s->pm, ox + x, oy + l->y, 1, l->h - 1, C_TEXT);
	}
	draw_unclip(s);
	ui_scrollbar(s->pm, w->x + w->w - UI_SCROLL_W - 2, w->y + 2, w->h - 4, bar.first, w->h - 4, total_h);
}

static void show_caret(void)
{
	lay_out_changed(view_w());
	const Line *l = &lines[line_of(caret)];
	if (l->y < bar.first)
		bar.first = l->y - 4 < 0 ? 0 : l->y - 4;
	else if (l->y + l->h > bar.first + view->h - 4)
		bar.first = l->y + l->h - (view->h - 4) + 4;
}

/* ----- the bar: the format of what's selected, or of what's typed next ----- */

static void update_title(void)
{
	Display *d = ui_display();
	char t[PATH_MAX + 64];
	const char *name = strrchr(path, '/');
	snprintf(t, sizeof t, "%s - %s", *path ? (name ? name + 1 : path) : _("Document"), _("WordPad"));
	XStoreName(d, win->xwin, t);
	XChangeProperty(d, win->xwin, XInternAtom(d, "_NET_WM_NAME", False), XInternAtom(d, "UTF8_STRING", False), 8,
	                PropModeReplace, (unsigned char *)t, (int)strlen(t));
}

static void sync_bar(void)
{
	const Style *s = &doc.styles[cur_style];
	font_c->value = -1;
	for (int i = 0; i < nfamilies; i++)
		if (!strcasecmp(families[i], s->family))
			font_c->value = i;
	size_c->value = -1;
	for (int i = 0; i < NSIZES; i++)
		if (point_sizes[i] == s->size)
			size_c->value = i;
	color_c->value = -1;
	for (int i = 0; i < 16; i++)
		if (colours[i] == s->color)
			color_c->value = i;
	char t[128];
	const Line *l = &lines[line_of(caret)];
	snprintf(t, sizeof t, _("Line %d, Column %d"), line_of(caret) + 1, caret - l->start + 1);
	if (strcmp(status->text, t))
		ui_set_text(status, t);
	ui_redraw(win);
}

/* the caret moved: what's typed next takes the style of what's before it */
static void moved(int keep_goal)
{
	lay_out_changed(view_w());
	if (caret == anchor)
		cur_style = doc.ch[caret > 0 && doc.ch[caret - 1].cp != '\n' ? caret - 1 : caret].style;
	else
		cur_style = doc.ch[caret < anchor ? caret : anchor].style;
	if (!keep_goal)
		goal_x = -1;
	typing_at = -1;
	blink = 1;
	show_caret();
	sync_bar();
}

static void changed(void)
{
	lay_out_changed(view_w());
	blink = 1;
	show_caret();
	sync_bar();
}

/* ----- editing ----- */

static void delete_selection(void)
{
	int a = caret < anchor ? caret : anchor, b = caret < anchor ? anchor : caret;
	if (a < b)
		edit(a, b - a, NULL, 0);
	caret = anchor = a;
}

/* text put in at the caret, in the style in use (what's selected goes); a new line begins a paragraph set as
 * the one it's in */
static void insert_text(const char *s, size_t len)
{
	Ch *in = malloc((len + 1) * sizeof *in);
	if (!in)
		return;
	int n = 0, para = doc.ch[para_end(caret < anchor ? caret : anchor)].para;
	for (const unsigned char *p = (const unsigned char *)s, *e = p + len; p < e;) {
		uint32_t c = utf8_get(&p, e);
		if (c < 0x20 && c != '\n' && c != '\t')   /* (a carriage return among them) */
			continue;
		in[n++] = (Ch){c, (uint16_t)cur_style, (uint8_t)para};
	}
	delete_selection();
	edit(caret, 0, in, n);
	caret = anchor = caret + n;
	free(in);
	changed();
}

/* the characters of the selection given another style, each by `change` */
static void restyle(void (*change)(Style *s, int arg), int arg)
{
	int a = caret < anchor ? caret : anchor, b = caret < anchor ? anchor : caret;
	Style s = doc.styles[cur_style];
	change(&s, arg);
	cur_style = doc_style(&doc, &s);
	if (a < b) {
		Ch *c = malloc((size_t)(b - a) * sizeof *c);
		if (!c)
			return;
		memcpy(c, doc.ch + a, (size_t)(b - a) * sizeof *c);
		for (int i = 0, was = -1, now = 0; i < b - a; i++) {   /* (a run in one style: looked up once) */
			if (c[i].style != was) {
				Style t = doc.styles[was = c[i].style];
				change(&t, arg);
				now = doc_style(&doc, &t);
			}
			c[i].style = (uint16_t)now;
		}
		doc_group(&doc);
		edit(a, b - a, c, b - a);
		free(c);
	} else if (doc.ch[caret].cp == '\n' && (caret == 0 || doc.ch[caret - 1].cp == '\n')) {
		/* (an empty paragraph: its new line keeps the style, for the line's height and for coming back to) */
		Ch nl = doc.ch[caret];
		nl.style = (uint16_t)cur_style;
		doc_group(&doc);
		edit(caret, 1, &nl, 1);
	}
	typing_at = -1;
	changed();
}

static void set_family(Style *s, int i) { snprintf(s->family, sizeof s->family, "%s", families[i]); }
static void set_size(Style *s, int pt) { s->size = pt; }
static void set_colour(Style *s, int i) { s->color = colours[i]; }
static void set_flag(Style *s, int f) { s->flags |= (unsigned)f; }
static void clear_flag(Style *s, int f) { s->flags &= ~(unsigned)f; }

static void toggle(int flag)
{
	restyle(doc.styles[cur_style].flags & (unsigned)flag ? clear_flag : set_flag, flag);
}

/* the paragraphs the selection touches set otherwise: their new lines put back with it */
static void set_paragraphs(int mask, int value)
{
	int a = caret < anchor ? caret : anchor, b = caret < anchor ? anchor : caret;
	doc_group(&doc);
	for (int e = para_end(a);; e = para_end(e + 1)) {
		Ch nl = doc.ch[e];
		nl.para = (uint8_t)((nl.para & ~mask) | value);
		edit(e, 1, &nl, 1);
		if (e >= b || e >= doc.n - 1)
			break;
	}
	typing_at = -1;
	changed();
}

static int word_start(int p)
{
	while (p > 0 && doc.ch[p - 1].cp == ' ')
		p--;
	while (p > 0 && doc.ch[p - 1].cp != ' ' && doc.ch[p - 1].cp != '\n')
		p--;
	return p;
}

static int word_end(int p)
{
	while (p < doc.n - 1 && doc.ch[p].cp != ' ' && doc.ch[p].cp != '\n')
		p++;
	while (p < doc.n - 1 && doc.ch[p].cp == ' ')
		p++;
	return p;
}

/* ----- the clipboard: plain text to other programs; our own text comes back as it was ----- */

static Ch *kept;
static int nkept, nkept_styles;
static char *kept_text;
static Style *kept_styles;   /* (the document's styles as they were then: what the kept characters' numbers mean) */

static void copy(void)
{
	int a = caret < anchor ? caret : anchor, b = caret < anchor ? anchor : caret;
	if (a == b)
		return;
	free(kept), free(kept_text), free(kept_styles);
	kept = malloc((size_t)(b - a) * sizeof *kept);
	kept_styles = malloc((size_t)doc.nstyles * sizeof *kept_styles);   /* (another document numbers them otherwise) */
	int bytes;
	kept_text = para_text(a, b, &bytes);
	nkept = kept && kept_styles && kept_text ? b - a : 0;
	nkept_styles = nkept ? doc.nstyles : 0;
	if (nkept) {
		memcpy(kept, doc.ch + a, (size_t)nkept * sizeof *kept);
		memcpy(kept_styles, doc.styles, (size_t)doc.nstyles * sizeof *kept_styles);
	}
	if (kept_text)
		clip_set_text(kept_text);
}

static void pasted(const char *s, size_t len)
{
	if (!s || !len)
		return;
	doc_group(&doc);
	if (nkept && strlen(kept_text) == len && !memcmp(kept_text, s, len)) {
		Ch *in = malloc((size_t)nkept * sizeof *in);
		int *now = malloc((size_t)nkept_styles * sizeof *now);   /* each kept style's number here (-1: not asked yet) */
		if (!in || !now) {
			free(in), free(now);
			return;
		}
		memset(now, -1, (size_t)nkept_styles * sizeof *now);
		for (int i = 0; i < nkept; i++) {
			int st = kept[i].style < nkept_styles ? kept[i].style : 0;
			if (now[st] < 0)
				now[st] = doc_style(&doc, &kept_styles[st]);
			in[i] = kept[i], in[i].style = (uint16_t)now[st];
		}
		delete_selection();
		edit(caret, 0, in, nkept);
		caret = anchor = caret + nkept;
		free(in), free(now);
		changed();
	} else
		insert_text(s, len);
	typing_at = -1;
}

static void cut(void)
{
	if (caret == anchor)
		return;
	copy();
	doc_group(&doc);
	delete_selection();
	typing_at = -1;
	changed();
}

static void undo(int again)
{
	int c = again ? doc_redo(&doc) : doc_undo(&doc);
	if (c < 0)
		return;
	caret = anchor = c;
	typing_at = -1;
	stale();
	moved(0);
}

/* ----- the keyboard and the mouse ----- */

static void move_to(int pos, int select, int keep_goal)
{
	caret = pos < 0 ? 0 : pos > doc.n - 1 ? doc.n - 1 : pos;
	if (!select)
		anchor = caret;
	moved(keep_goal);
}

static void move_lines(int by, int select)
{
	int k = line_of(caret);
	if (goal_x < 0)
		goal_x = x_of(&lines[k], caret);
	k += by;
	k = k < 0 ? 0 : k >= nlines ? nlines - 1 : k;
	move_to(pos_at(&lines[k], goal_x), select, 1);
}

static int on_text(Widget *w, KeySym sym, const char *chars, int n, unsigned state)
{
	(void)w;
	int shift = (state & ShiftMask) != 0, ctrl = (state & ControlMask) != 0, k;
	if (state & Mod1Mask)
		return 0;
	switch (sym) {
	case XK_Left: move_to(ctrl ? word_start(caret) : !shift && caret != anchor ? (caret < anchor ? caret : anchor) : caret - 1, shift, 0); return 1;
	case XK_Right: move_to(ctrl ? word_end(caret) : !shift && caret != anchor ? (caret > anchor ? caret : anchor) : caret + 1, shift, 0); return 1;
	case XK_Up: move_lines(-1, shift); return 1;
	case XK_Down: move_lines(1, shift); return 1;
	case XK_Prior: move_lines(-(view->h / 20), shift); return 1;
	case XK_Next: move_lines(view->h / 20, shift); return 1;
	case XK_Home: move_to(ctrl ? 0 : lines[line_of(caret)].start, shift, 0); return 1;
	case XK_End:
		k = line_of(caret);
		move_to(ctrl ? doc.n - 1 : lines[k].end > lines[k].start && doc.ch[lines[k].end].cp != '\n' ? lines[k].end - 1 : lines[k].end,
		        shift, 0);
		return 1;
	case XK_BackSpace:
	case XK_Delete:
		doc_group(&doc);
		if (caret == anchor) {
			if (sym == XK_BackSpace && caret > 0)
				anchor = ctrl ? word_start(caret) : caret - 1;
			else if (sym == XK_Delete && caret < doc.n - 1)
				anchor = ctrl ? word_end(caret) : caret + 1;
		}
		delete_selection();
		typing_at = -1;
		changed();
		return 1;
	case XK_Return:
	case XK_KP_Enter:
		doc_group(&doc);
		insert_text("\n", 1);
		typing_at = -1;
		return 1;
	case XK_Tab: chars = "\t", n = 1; break;
	default: break;
	}
	if (ctrl) {
		switch (sym) {
		case XK_a: case XK_A: anchor = 0, caret = doc.n - 1; moved(0); return 1;
		case XK_c: case XK_C: copy(); return 1;
		case XK_x: case XK_X: cut(); return 1;
		case XK_v: case XK_V: clip_paste_text(pasted); return 1;
		case XK_z: case XK_Z: undo(shift); return 1;
		case XK_y: case XK_Y: undo(1); return 1;
		case XK_b: case XK_B: toggle(S_BOLD); return 1;
		case XK_i: case XK_I: toggle(S_ITALIC); return 1;
		case XK_u: case XK_U: toggle(S_UNDER); return 1;
		case XK_e: case XK_E: set_paragraphs(P_ALIGN, P_CENTER); return 1;
		case XK_l: case XK_L: set_paragraphs(P_ALIGN, P_LEFT); return 1;
		case XK_r: case XK_R: set_paragraphs(P_ALIGN, P_RIGHT); return 1;
		default: return 0;
		}
	}
	if (n <= 0 || ((unsigned char)chars[0] < 0x20 && chars[0] != '\t'))
		return 0;
	/* (typing: a run of it is undone together, a word at a time) */
	if (typing_at != caret || caret != anchor || chars[0] == ' ')
		doc_group(&doc);
	insert_text(chars, (size_t)n);
	typing_at = caret;
	return 1;
}

static int pos_of_point(int px, int py)
{
	int y = py - view->y - 2 + bar.first, lo = 0, hi = nlines - 1;
	while (lo < hi) {   /* (the last line that begins at or above it) */
		int mid = (lo + hi + 1) / 2;
		if (lines[mid].y <= y)
			lo = mid;
		else
			hi = mid - 1;
	}
	return pos_at(&lines[lo], px - view->x - 2);
}

static void context_menu(int x_root, int y_root);

static int event(Widget *w, XEvent *e)
{
	static int on_bar;
	static Time last;
	if (e->type == ButtonPress) {
		XButtonEvent *b = &e->xbutton;
		if (b->button == Button4 || b->button == Button5) {
			bar.first += b->button == Button4 ? -60 : 60;
			ui_bar_clamp(&bar);
			ui_damage(w);
		} else if (b->button == Button1 && b->x >= w->x + w->w - UI_SCROLL_W - 2) {
			on_bar = 1;
			ui_bar_press(&bar, b->y - w->y - 2, w->h - 4);
		} else if (b->button == Button1) {
			int p = pos_of_point(b->x, b->y);
			if (b->time - last < 400 && p == caret) {   /* (twice: the word) */
				anchor = word_start(p < doc.n - 1 ? p + 1 : p);
				caret = word_end(p);
				while (caret > anchor && doc.ch[caret - 1].cp == ' ')
					caret--;
				moved(0);
			} else {
				move_to(p, (b->state & ShiftMask) != 0, 0);
				dragging = 1;
			}
			last = b->time;
		} else if (b->button == Button3 && b->x < w->x + w->w - UI_SCROLL_W - 2) {
			int p = pos_of_point(b->x, b->y), lo = caret < anchor ? caret : anchor, hi = caret < anchor ? anchor : caret;
			if (lo == hi || p < lo || p > hi)   /* (the caret goes there, unless it's in what's selected) */
				move_to(p, 0, 0);
			context_menu(b->x_root, b->y_root);
		}
		return 1;
	}
	if (e->type == MotionNotify) {
		if (on_bar)
			ui_bar_motion(&bar, e->xmotion.y - w->y - 2);
		else if (dragging) {
			int p = pos_of_point(e->xmotion.x, e->xmotion.y);
			if (p != caret)
				move_to(p, 1, 0);
		}
		return 1;
	}
	if (e->type == ButtonRelease && e->xbutton.button == Button1) {
		if (on_bar)
			ui_bar_release(&bar), on_bar = 0;
		dragging = 0;
	}
	return e->type == ButtonRelease;
}

static void blink_tick(void *arg)
{
	(void)arg;
	blink = !blink;
	if (caret == anchor)
		ui_damage(view);
	ui_timer(530, blink_tick, NULL);
}

/* ----- the strip of buttons: B I U, left centre right, bullets ----- */

enum { T_BOLD, T_ITALIC, T_UNDER, T_LEFT, T_CENTER, T_RIGHT, T_BULLET, NT };

static int strip_x(int i)
{
	return i * 24 + (i >= T_LEFT ? 8 : 0) + (i >= T_BULLET ? 8 : 0);
}

static int strip_on(int i)
{
	unsigned f = doc.styles[cur_style].flags;
	int para = doc.ch[para_end(caret)].para;
	return i == T_BOLD ? (f & S_BOLD) != 0 : i == T_ITALIC ? (f & S_ITALIC) != 0 : i == T_UNDER ? (f & S_UNDER) != 0
	       : i == T_BULLET ? (para & P_BULLET) != 0 : (para & P_ALIGN) == i - T_LEFT;
}

static void strip_draw(Widget *w, Surface *s)
{
	static BFont *letters[3];
	static const char *const letter[3] = {"B", "I", "U"};
	fill(s->pm, w->x, w->y, w->w, w->h, C_FACE);
	for (int i = 0; i < NT; i++) {
		int x = w->x + strip_x(i), y = w->y, on = strip_on(i);
		if (on) {
			dither(s->pm, x, y, 23, 22);
			bevel(s->pm, x, y, 23, 22, BEVEL_PRESSED);
		} else
			bevel(s->pm, x, y, 23, 22, BEVEL_RAISED);
		x += on, y += on;
		if (i <= T_UNDER) {
			if (!letters[i])
				letters[i] = font_open(ui_display(), i == T_BOLD ? "Liberation Serif:pixelsize=15:bold"
				                                     : i == T_ITALIC ? "Liberation Serif:pixelsize=15:bold:italic"
				                                                     : "Liberation Serif:pixelsize=15");
			BFont *f = letters[i] ? letters[i] : ui_font(1);
			int tw = font_width(f, letter[i], 1), tx = x + (23 - tw) / 2;
			font_draw(f, s, tx, y + 3 + font_ascent(f), C_TEXT, letter[i], 1);
			if (i == T_UNDER)
				line(s->pm, tx, y + 5 + font_ascent(f), tx + tw - 1, y + 5 + font_ascent(f), C_TEXT);
		} else if (i == T_BULLET) {   /* (a window laid out right to left: drawn the other way round, as the page
			                                 keeps its left to right) */
			int m = s->mirror;
			for (int r = 0; r < 3; r++) {
				fill(s->pm, x + (m ? 16 : 5), y + 6 + r * 4, 2, 2, C_TEXT);
				line(s->pm, x + (m ? 5 : 9), y + 7 + r * 4, x + (m ? 13 : 17), y + 7 + r * 4, C_TEXT);
			}
		} else   /* (lines of unequal length, to the side they're set: the page's side, mirrored or not) */
			for (int r = 0; r < 5; r++) {
				int side = s->mirror ? (i == T_LEFT ? T_RIGHT : i == T_RIGHT ? T_LEFT : i) : i;
				int len = r & 1 ? 8 : 13, lx = side == T_LEFT ? x + 5 : side == T_RIGHT ? x + 18 - len : x + 5 + (13 - len) / 2;
				line(s->pm, lx, y + 5 + r * 3, lx + len - 1, y + 5 + r * 3, C_TEXT);
			}
	}
}

static int strip_event(Widget *w, XEvent *e)
{
	if (e->type != ButtonPress || e->xbutton.button != Button1)
		return 1;
	for (int i = 0; i < NT; i++)
		if (e->xbutton.x >= w->x + strip_x(i) && e->xbutton.x < w->x + strip_x(i) + 23) {
			if (i <= T_UNDER)
				toggle(i == T_BOLD ? S_BOLD : i == T_ITALIC ? S_ITALIC : S_UNDER);
			else if (i == T_BULLET)
				set_paragraphs(P_BULLET, strip_on(T_BULLET) ? 0 : P_BULLET);
			else
				set_paragraphs(P_ALIGN, i - T_LEFT);
		}
	win->focus = view;
	ui_redraw(win);
	return 1;
}

static void font_chosen(Widget *w)
{
	if (w->value >= 0 && w->value < nfamilies)
		restyle(set_family, w->value);
	win->focus = view;
}

static void size_chosen(Widget *w)
{
	if (w->value >= 0 && w->value < NSIZES)
		restyle(set_size, point_sizes[w->value]);
	win->focus = view;
}

static void colour_chosen(Widget *w)
{
	if (w->value >= 0 && w->value < 16)
		restyle(set_colour, w->value);
	win->focus = view;
}

static int by_name(const void *a, const void *b)
{
	return strcasecmp(a, b);
}

static void list_families(void)
{
	FcPattern *pat = FcPatternCreate();
	FcObjectSet *os = FcObjectSetBuild(FC_FAMILY, (char *)NULL);
	FcFontSet *fs = pat && os ? FcFontList(NULL, pat, os) : NULL;
	for (int i = 0; fs && i < fs->nfont && nfamilies < 400; i++) {
		FcChar8 *fam;
		int known = 0;
		if (FcPatternGetString(fs->fonts[i], FC_FAMILY, 0, &fam) != FcResultMatch)
			continue;
		for (int k = 0; k < nfamilies; k++)
			known |= !strcasecmp(families[k], (const char *)fam);
		if (!known)
			snprintf(families[nfamilies++], sizeof families[0], "%.63s", (const char *)fam);
	}
	if (fs)
		FcFontSetDestroy(fs);
	if (os)
		FcObjectSetDestroy(os);
	if (pat)
		FcPatternDestroy(pat);
	qsort(families, (size_t)nfamilies, sizeof families[0], by_name);
}

/* ----- files ----- */

static const char *const open_exts[] = {"rtf", "txt", NULL};
static void (*after_ask)(void);

static void fresh(void)
{
	forget_fonts();
	caret = anchor = 0, bar.first = 0;
	stale();
	lay_out(view_w());
	update_title();
	moved(0);
}

static void new_doc(void)
{
	doc_free(&doc);
	doc_init(&doc);
	*path = 0, as_text = 0;
	fresh();
}

static void open_path(const char *p)
{
	Doc d;
	doc_init(&d);
	int text = rtf_load(&d, p) != 0;
	if (text && txt_load(&d, p) != 0) {
		char t[PATH_MAX + 64];
		snprintf(t, sizeof t, _("%s couldn't be opened."), p);
		doc_free(&d);
		ui_message(_("WordPad"), t);
		return;
	}
	doc_free(&doc);
	doc = d;
	snprintf(path, sizeof path, "%s", p);
	as_text = text;
	recent_note(p, "WordPad", "deskpad-wordpad %f");
	fresh();
}

static int save_to(const char *p, int text)
{
	if ((text ? txt_save(&doc, p) : rtf_save(&doc, p)) != 0) {
		char t[PATH_MAX + 64];
		snprintf(t, sizeof t, _("%s couldn't be saved."), p);
		ui_message(_("WordPad"), t);
		return 0;
	}
	snprintf(path, sizeof path, "%s", p);
	as_text = text;
	doc.changed = 0;
	update_title();
	return 1;
}

static void saved_as(const char *p, int type)
{
	if (p && *p && save_to(p, type == 1))
		recent_note(p, "WordPad", "deskpad-wordpad %f");
}

static void save_as(void)
{
	char dir[PATH_MAX], name[NAME_MAX + 8];
	const char *types[2] = {_("Rich Text Format (*.rtf)"), _("Text Document (*.txt)")};
	static const char *const exts[2] = {".rtf", ".txt"};
	const char *base = strrchr(path, '/');
	if (*path)
		snprintf(dir, sizeof dir, "%s", path), snprintf(name, sizeof name, "%.255s", base ? base + 1 : path);
	else {
		if (!config_user_dir("DOCUMENTS", "Documents", dir, sizeof dir))
			snprintf(dir, sizeof dir, "%s", getenv("HOME") ? getenv("HOME") : "/");
		snprintf(name, sizeof name, "%s.rtf", _("Document"));
	}
	file_save_as(win, dir, name, types, exts, 2, as_text, saved_as);
}

static void save(void)
{
	if (!*path)
		save_as();
	else
		save_to(path, as_text);
}

/* something that would lose the document (New, Open, closing): done at once when nothing's unsaved, else asked */
static void answered(int yes, void *arg)
{
	(void)arg;
	void (*then)(void) = after_ask;
	after_ask = NULL;
	if (yes && then)
		then();
}

static void unless_unsaved(void (*then)(void))
{
	if (!doc.changed) {
		then();
		return;
	}
	after_ask = then;
	ui_confirm(_("WordPad"), _("The document has changes that haven't been saved. Go on without saving them?"),
	           "dialog-warning", _("Yes"), _("No"), answered, NULL);
}

static void picked(const char *p)
{
	if (p && *p)
		open_path(p);
}

static void open_dialog(void)
{
	char dir[PATH_MAX];
	if (*path)
		snprintf(dir, sizeof dir, "%s", path);
	else if (!config_user_dir("DOCUMENTS", "Documents", dir, sizeof dir))
		snprintf(dir, sizeof dir, "%s", getenv("HOME") ? getenv("HOME") : "/");
	file_browse(win, dir, open_exts, "x-office-document", picked);
}

static void quit(void)
{
	clip_keep();
	ui_close(win);
}

static void closing(UiWindow *uw)
{
	(void)uw;
	unless_unsaved(quit);
}

/* ----- Find ----- */

static UiWindow *find_win;
static Widget *find_e;

static void find_next(Widget *w)
{
	(void)w;
	size_t len = strlen(find_e->text);
	if (!len)
		return;
	int from = caret > anchor ? caret : anchor;
	for (int pass = 0; pass < 2; pass++, from = 0)
		for (int i = from; i < doc.n - 1; i++) {
			/* (the text at i, as UTF-8, against what's looked for, letters' case aside for ASCII) */
			char t[4];
			size_t k = 0;
			int j = i;
			while (k < len && j < doc.n - 1) {
				int u = utf8_put(doc.ch[j].cp, t);
				if (k + (size_t)u > len || strncasecmp(t, find_e->text + k, (size_t)u))
					break;
				k += (size_t)u, j++;
			}
			if (k == len) {
				anchor = i, caret = j;
				moved(0);
				return;
			}
		}
	ui_message(_("WordPad"), _("The text wasn't found."));
}

static void find_gone(UiWindow *uw)
{
	(void)uw;
	find_win = NULL;
}

static void find_dialog(void)
{
	if (find_win) {
		XRaiseWindow(ui_display(), find_win->xwin);
		return;
	}
	find_win = ui_window(_("Find"), 360, 76, 1);
	if (!find_win)
		return;
	find_win->on_destroy = find_gone;
	ui_add(find_win, UI_LABEL, 10, 15, 80, 16, _("Find what:"));
	find_e = ui_add(find_win, UI_EDIT, 92, 12, 168, 21, "");
	find_e->on_activate = find_next;
	Widget *b = ui_add(find_win, UI_BUTTON, 270, 11, 80, 23, _("Find Next"));
	b->on_change = find_next;
	b->is_default = 1;
	find_win->focus = find_e;
	ui_show(find_win);
}

/* ----- what Spelling and Grammar asks of the document ----- */

static char *host_text(void *arg, long pos, long *start, int *at, long *next, int *n)
{
	(void)arg;
	int p = pos < 0 ? 0 : pos > doc.n - 1 ? doc.n - 1 : (int)pos, a = para_start(p), e = para_end(p);
	free(para_text(a, p, at));
	*start = a, *next = e + 1 < doc.n ? e + 1 : -1;
	return para_text(a, e, n);
}

static void host_show(void *arg, long start, int at, int len)
{
	(void)arg;
	anchor = (int)start + chars_in((int)start, at);
	caret = anchor + chars_in(anchor, len);
	moved(0);
}

/* (the words put in keep the look of the ones they replace) */
static long host_replace(void *arg, long start, int at, int len, const char *with)
{
	host_show(arg, start, at, len);
	int was = doc.n;
	cur_style = doc.ch[anchor].style;
	doc_group(&doc);
	insert_text(with, strlen(with));
	doc_group(&doc);
	typing_at = -1;
	return doc.n - was;
}

static long host_caret(void *arg)
{
	(void)arg;
	return caret < anchor ? caret : anchor;
}

static void proof_news(void) { ui_damage(view); }

static void proof_kept(int kinds)
{
	char p[PATH_MAX];
	config_path(p, sizeof p, "wordpad.conf");
	Config *c = config_load(p);
	config_set_bool(c, "wordpad", "check_spelling", (kinds & PROOF_SPELL) != 0);
	config_set_bool(c, "wordpad", "check_grammar", (kinds & PROOF_GRAMMAR) != 0);
	config_save(c, p);
	config_free(c);
}

static void proof_load(void)
{
	char p[PATH_MAX];
	proof = (ProofHost){.owner = win, .text = host_text, .show = host_show, .replace = host_replace, .caret = host_caret};
	config_path(p, sizeof p, "wordpad.conf");
	Config *c = config_load(p);
	proof_start((config_bool(c, "wordpad", "check_spelling", 0) ? PROOF_SPELL : 0) |
	            (config_bool(c, "wordpad", "check_grammar", 0) ? PROOF_GRAMMAR : 0), proof_news, proof_kept);
	config_free(c);
}

/* ----- the menus ----- */

enum { M_NEW = 1, M_OPEN, M_SAVE, M_SAVE_AS, M_EXIT, M_UNDO, M_REDO, M_CUT, M_COPY, M_PASTE, M_ALL, M_FIND, M_BOLD,
       M_ITALIC, M_UNDER, M_LEFT, M_CENTER, M_RIGHT, M_BULLET, M_ABOUT };

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	if (proof_chosen(&proof, id))
		return;
	switch (id) {
	case M_NEW: unless_unsaved(new_doc); break;
	case M_OPEN: unless_unsaved(open_dialog); break;
	case M_SAVE: save(); break;
	case M_SAVE_AS: save_as(); break;
	case M_EXIT: closing(win); break;
	case M_UNDO: undo(0); break;
	case M_REDO: undo(1); break;
	case M_CUT: cut(); break;
	case M_COPY: copy(); break;
	case M_PASTE: clip_paste_text(pasted); break;
	case M_ALL: anchor = 0, caret = doc.n - 1, moved(0); break;
	case M_FIND: find_dialog(); break;
	case M_BOLD: toggle(S_BOLD); break;
	case M_ITALIC: toggle(S_ITALIC); break;
	case M_UNDER: toggle(S_UNDER); break;
	case M_LEFT: case M_CENTER: case M_RIGHT: set_paragraphs(P_ALIGN, id - M_LEFT); break;
	case M_BULLET: set_paragraphs(P_BULLET, strip_on(T_BULLET) ? 0 : P_BULLET); break;
	case M_ABOUT:
		ui_message(_("About WordPad"), _("WordPad\n\nA word processor for letters and notes, part of Deskpad."));
		break;
	default: break;
	}
}

static void menubar_clicked(Widget *w)
{
	int sel = caret != anchor, align = doc.ch[para_end(caret)].para & P_ALIGN;
	unsigned f = doc.styles[cur_style].flags;
	const UiMenuItem file[] = {
		{.label = _("New\tCtrl+N"), .id = M_NEW}, {.label = _("Open...\tCtrl+O"), .id = M_OPEN},
		{.label = _("Save\tCtrl+S"), .id = M_SAVE}, {.label = _("Save As..."), .id = M_SAVE_AS}, {.separator = 1},
		{.label = _("Exit"), .id = M_EXIT}};
	const UiMenuItem edit[] = {
		{.label = _("Undo\tCtrl+Z"), .id = M_UNDO, .disabled = !doc.undo},
		{.label = _("Redo\tCtrl+Y"), .id = M_REDO, .disabled = !doc.redo}, {.separator = 1},
		{.label = _("Cut\tCtrl+X"), .id = M_CUT, .disabled = !sel}, {.label = _("Copy\tCtrl+C"), .id = M_COPY, .disabled = !sel},
		{.label = _("Paste\tCtrl+V"), .id = M_PASTE}, {.separator = 1},
		{.label = _("Select All\tCtrl+A"), .id = M_ALL}, {.label = _("Find...\tCtrl+F"), .id = M_FIND}};
	const UiMenuItem format[] = {
		{.label = _("Bold\tCtrl+B"), .id = M_BOLD, .checked = (f & S_BOLD) != 0},
		{.label = _("Italic\tCtrl+I"), .id = M_ITALIC, .checked = (f & S_ITALIC) != 0},
		{.label = _("Underline\tCtrl+U"), .id = M_UNDER, .checked = (f & S_UNDER) != 0}, {.separator = 1},
		{.label = _("Align Left\tCtrl+L"), .id = M_LEFT, .radio = 1, .checked = align == P_LEFT},
		{.label = _("Center\tCtrl+E"), .id = M_CENTER, .radio = 1, .checked = align == P_CENTER},
		{.label = _("Align Right\tCtrl+R"), .id = M_RIGHT, .radio = 1, .checked = align == P_RIGHT}, {.separator = 1},
		{.label = _("Bullet Style"), .id = M_BULLET, .checked = strip_on(T_BULLET)}};
	const UiMenuItem help[] = {{.label = _("About WordPad"), .id = M_ABOUT}};
	if (w->value == 0)
		ui_menubar_open(w, file, sizeof file / sizeof *file, menu_chosen);
	else if (w->value == 1)
		ui_menubar_open(w, edit, sizeof edit / sizeof *edit, menu_chosen);
	else if (w->value == 2)
		ui_menubar_open(w, format, sizeof format / sizeof *format, menu_chosen);
	else if (w->value == 3) {
		UiMenuItem tools[PROOF_TOOLS];
		int n = proof_tools(&proof, tools);
		ui_menubar_open(w, tools, n, menu_chosen);
	} else
		ui_menubar_open(w, help, 1, menu_chosen);
}

/* (what's wrong with the word there first) */
static void context_menu(int x_root, int y_root)
{
	int sel = caret != anchor;
	const UiMenuItem own[] = {{.label = _("Cut"), .id = M_CUT, .disabled = !sel}, {.label = _("Copy"), .id = M_COPY, .disabled = !sel},
	                          {.label = _("Paste"), .id = M_PASTE}, {.separator = 1}, {.label = _("Select All"), .id = M_ALL}};
	UiMenuItem m[PROOF_ITEMS + 5];
	int k = proof_menu(&proof, caret, m);
	memcpy(m + k, own, sizeof own);
	ui_menu(win, m, k + 5, x_root, y_root, menu_chosen);
}

static int key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw;
	if (sym == XK_F7 && !(state & (ControlMask | Mod1Mask | ShiftMask))) {
		proof_dialog(&proof);
		return 1;
	}
	if (!(state & ControlMask) || (state & Mod1Mask))
		return 0;
	int id = sym == XK_n || sym == XK_N ? M_NEW : sym == XK_o || sym == XK_O ? M_OPEN : sym == XK_s || sym == XK_S ? M_SAVE
	         : sym == XK_f || sym == XK_F ? M_FIND : 0;
	if (id)
		menu_chosen(win, id);
	return id != 0;
}

static void layout(UiWindow *uw)
{
	menubar->x = 0, menubar->y = 0, menubar->w = uw->w, menubar->h = BAR_H;
	view->x = 2, view->y = TOP, view->w = uw->w - 4, view->h = uw->h - TOP - STATUS_H - 2;
	status->x = 6, status->y = uw->h - STATUS_H + 2, status->w = uw->w - 12, status->h = 16;
	stale();
}

static int hook(XEvent *e)
{
	return clip_event(e);
}

int main(int argc, char **argv)
{
	ui_set_class("deskpad-wordpad");
	if (ui_init()) {
		fprintf(stderr, "deskpad-wordpad: can't open the display\n");
		return 1;
	}
	clip_init(ui_display());
	ui_event_hook(hook);
	doc_init(&doc);
	win = ui_window(_("WordPad"), 720, 540, 0);
	if (!win)
		return 1;
	ui_window_icon_named(win, "deskpad-wordpad");
	ui_main_window(win);
	win->on_resize = layout;
	win->on_close = closing;
	win->on_key = key;
	menubar = ui_add(win, UI_MENUBAR, 0, 0, 10, 10, "");
	const char *const menus[] = {_("File"), _("Edit"), _("Format"), _("Tools"), _("Help")};
	ui_set_items(menubar, menus, 5);
	menubar->on_change = menubar_clicked;
	list_families();
	const char *names[400];
	for (int i = 0; i < nfamilies; i++)
		names[i] = families[i];
	font_c = ui_add(win, UI_COMBO, 6, FMT_Y + 1, 190, 21, "");
	ui_set_items(font_c, names, nfamilies);
	font_c->on_change = font_chosen;
	size_c = ui_add(win, UI_COMBO, 202, FMT_Y + 1, 52, 21, "");
	const char *size_names[NSIZES];
	static char size_text[NSIZES][8];
	for (int i = 0; i < NSIZES; i++) {
		snprintf(size_text[i], sizeof size_text[i], "%d", point_sizes[i]);
		size_names[i] = size_text[i];
	}
	ui_set_items(size_c, size_names, NSIZES);
	size_c->on_change = size_chosen;
	strip = ui_add(win, UI_CUSTOM, 262, FMT_Y, strip_x(NT - 1) + 24, 23, "");
	strip->draw = strip_draw;
	strip->event = strip_event;
	color_c = ui_add(win, UI_COMBO, 262 + strip_x(NT - 1) + 32, FMT_Y + 1, 110, 21, "");
	const char *colour_names[16] = {_("Black"), _("Maroon"), _("Green"), _("Olive"), _("Navy"), _("Purple"), _("Teal"),
	                                _("Silver"), _("Gray"), _("Red"), _("Lime"), _("Yellow"), _("Blue"), _("Fuchsia"),
	                                _("Aqua"), _("White")};
	ui_set_items(color_c, colour_names, 16);
	color_c->on_change = colour_chosen;
	view = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	view->draw = draw;
	view->event = event;
	view->on_text = on_text;
	view->keep_ltr = 1;   /* (the page and its ruler as they print, in a window laid out right to left) */
	bar.owner = view;
	status = ui_add(win, UI_LABEL, 0, 0, 10, 10, "");
	layout(win);
	lay_out(view_w());
	if (argc > 1) {
		char real[PATH_MAX];
		open_path(realpath(argv[1], real) ? real : argv[1]);
	} else
		fresh();
	win->focus = view;
	ui_show(win);
	proof_load();
	ui_timer(530, blink_tick, NULL);
	ui_run();
	return 0;
}
