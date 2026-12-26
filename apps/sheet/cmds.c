/* What the menus, buttons and keys do to the cells: looks, copying and pasting, filling, rows and columns, sorting,
 * finding, and the sheets themselves. */
#include "../../common/clip.h"
#include "../../common/i18n.h"
#include "sheet.h"
#include "util.h"

#include <ctype.h>
#include <langinfo.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <wctype.h>

/* the cells chosen, no further than there's anything (all of a column is a million of them) */
static Rect used(Rect q)
{
	const Tab *t = cur();
	if (q.r1 == ROWS - 1)
		q.r1 = t->maxrow > q.r0 ? t->maxrow : q.r0;
	if (q.c1 == COLS - 1)
		q.c1 = t->maxcol > q.c0 ? t->maxcol : q.c0;
	return q;
}

/* ---------- looks ---------- */

static uint16_t looked(uint16_t st, const Look *l)
{
	Style s = book->style[st];
	if (l->what & LOOK_ALL)
		s = l->s;
	else {
		s.flags = (uint16_t)((s.flags | l->set) & ~l->clear);
		if (l->what & LOOK_FONT) snprintf(s.font, sizeof s.font, "%s", l->s.font), s.from.scheme = s.from.family = 0;
		if (l->what & LOOK_SIZE) s.size = l->s.size;
		if (l->what & LOOK_H) s.h = l->s.h;
		if (l->what & LOOK_V) s.v = l->s.v;
		if (l->what & LOOK_FMT) s.fmt = l->s.fmt;
		if (l->what & LOOK_COLOR) s.color = l->s.color, s.from.color[C_INK] = 0;
		if (l->what & LOOK_FILL) s.fill = l->s.fill, s.from.color[C_FILL] = 0, s.kept.pattern = 0;
	}
	return book_style(book, &s);
}

static int left_out(int r) { return row_hidden(cur(), r) & HID_FILTER; }   /* (by its filter: what's done to those round it isn't done to it) */

void restyle(Restyle f, const void *arg, const char *what)
{
	Rect q = chosen(), u = used(q);
	const Tab *t = cur();
	uint16_t from = 0, to = 0;
	int have = 0;
	edit_begin(book, what);
	if (q.r0 == 0 && q.r1 == ROWS - 1)   /* (all of its columns: what's empty too) */
		for (int c = q.c0; c <= q.c1; c++) {
			if (q.c1 == COLS - 1 && c > t->maxcol + 40)
				break;
			uint16_t was = c < t->ncst ? t->cst[c] : 0, now = f(was, 0, c, &q, arg);
			for (int r = 0; r <= t->maxrow; r++) {
				const Block *b = block_at(book, r, gcol(c));
				if (!b)
					r |= 255;
				else if (b->st && b->st[r & 255])
					edit_style(book, gcol(c), r, f(b->st[r & 255], r, c, &q, arg));
			}
			if (now != was)
				edit_column_style(book, book->active, c, now);
		}
	else {
		if (q.c1 == COLS - 1)
			u.c1 = u.c1 < 40 ? 40 : u.c1;
		for (int r = u.r0; r <= u.r1; r++)
			for (int c = u.c0; c <= u.c1 && !left_out(r); c++) {
				uint16_t st = book_get(book, gcol(c), r).st;
				if (arg && (!have || st != from))   /* (most are as the one before) */
					from = st, to = f(st, r, c, &q, arg), have = 1;
				edit_style(book, gcol(c), r, arg ? to : f(st, r, c, &q, arg));
			}
	}
	edit_end(book);
	refresh();
}

static uint16_t by_look(uint16_t st, int r, int c, const Rect *q, const void *arg)
{
	(void)r, (void)c, (void)q;
	return looked(st, arg);
}

void look(Look l, const char *what)
{
	if (edit_commit())
		restyle(by_look, &l, what);
}

static int border_how;
static uint16_t by_border(uint16_t st, int r, int c, const Rect *q, const void *arg)
{
	(void)arg;
	Style s = book->style[st];
	int how = border_how, e[4] = {c == q->c0, r == q->r0, c == q->c1, r == q->r1};
	s.kept.slant = how ? s.kept.slant : 0;
	for (int i = 0; i < 4; i++) {
		int line = -1;
		if (how == 0) line = L_NONE;
		else if (how == 1) line = L_THIN;
		else if (how == 2 || how == 3) line = e[i] ? how == 2 ? L_THIN : L_MEDIUM : -1;
		else if (how - 4 == i) line = e[i] ? L_THIN : -1;
		else if (how == 8) line = i == B_BOTTOM && e[i] ? L_DOUBLE : -1;
		else if (how == 9) line = (i == B_TOP || i == B_BOTTOM) && e[i] ? i == B_TOP ? L_THIN : L_MEDIUM : -1;
		if (line >= 0)
			s.border[i] = (uint8_t)line, s.bcolor[i] = 0, s.from.color[C_EDGE + i] = 0;
	}
	return book_style(book, &s);
}

void look_borders(int how)
{
	border_how = how;
	if (edit_commit())
		restyle(by_border, NULL, _("Borders"));
}

/* one more decimal place, or one less, in the format itself */
static uint16_t by_decimals(uint16_t st, int r, int c, const Rect *q, const void *arg)
{
	(void)q;
	Style s = book->style[st];
	const char *f = book->fmt[s.fmt];
	char o[256];
	int more = *(const int *)arg, n = 0;
	if (fmt_is_date(f) || strpbrk(f, "@/"))
		return st;
	if (!*f) {   /* (as it comes: as many as it shows, and one more or less) */
		char b[64];
		Val v = book_val(book, gcol(c), r);
		fmt_general(v.t == T_NUM ? v.d : 0, b, sizeof b, '.', 11);
		const char *p = strchr(b, '.');
		int k = (p && !strchr(b, 'E') ? (int)strlen(p + 1) : 0) + more;
		n = snprintf(o, sizeof o, "0%s", k > 0 ? "." : "");
		for (int i = 0; i < k && i < 20; i++)
			o[n++] = '0';
		o[n] = 0;
	} else {
		int quoted = 0, power = 0;
		for (const char *p = f; *p && n < 240; p++) {
			quoted ^= *p == '"';
			o[n++] = *p;
			if (quoted || *p == '"')
				continue;
			if (*p == '[')
				while (p[1] && *p != ']' && n < 240)
					o[n++] = *++p;
			power = *p != ';' && (power || ((*p == 'E' || *p == 'e') && p[1] && strchr("+-", p[1])));   /* (the figures of its power of ten aren't places) */
			int figure = !power && (*p == '0' || *p == '#' || *p == '?');
			if (!figure || (p[1] && strchr("0#?.,", p[1])))
				continue;
			int has = 0;   /* (the last figure of this section) */
			for (int i = n - 1; i >= 0 && o[i] != ';'; i--)
				has |= o[i] == '.';
			if (more > 0) {
				if (!has)
					o[n++] = '.';
				o[n++] = '0';
			} else if (has) {
				n--;
				if (o[n - 1] == '.')
					n--;
			}
		}
		o[n] = 0;
	}
	s.fmt = book_fmt(book, o);
	return book_style(book, &s);
}

void look_decimals(int more)
{
	if (edit_commit()) {
		static int m;
		m = more;
		restyle(by_decimals, &m, _("Decimal Places"));
	}
}

static UiWindow *name_win;
static Cell *brush;
static Tab brush_rules;                  /* (only its conditional formats: the sheet's it was taken from) */
static Rect brush_q;
static int bh, bw, brush_keep;
int painter_on(void) { return brush != NULL; }

void cmd_painter(int keep)
{
	free(brush);
	if (brush && !keep) {
		brush = NULL;
		refresh();
		return;
	}
	Rect q = used(chosen());
	bh = q.r1 - q.r0 + 1, bw = q.c1 - q.c0 + 1, brush_keep = keep;
	bh = bh > 1000 ? 1000 : bh, bw = bw > 200 ? 200 : bw;
	brush_q = (Rect){q.r0, q.c0, q.r0 + bh - 1, q.c0 + bw - 1};
	conds_drop(&brush_rules), conds_copy(&brush_rules, cur());
	brush = calloc((size_t)bh * (size_t)bw, sizeof *brush);
	for (int i = 0; brush && i < bh * bw; i++)
		brush[i] = book_get(book, gcol(q.c0 + i % bw), q.r0 + i / bw);
	refresh();
}

void painter_used(void)
{
	Rect q = used(chosen());
	if (q.r0 == q.r1 && q.c0 == q.c1)   /* (one cell pointed at: as much as was taken) */
		q.r1 = q.r0 + bh - 1 < ROWS ? q.r0 + bh - 1 : ROWS - 1, q.c1 = q.c0 + bw - 1 < COLS ? q.c0 + bw - 1 : COLS - 1;
	edit_begin(book, _("Format Painter"));
	for (int r = q.r0; r <= q.r1; r++)
		for (int c = q.c0; c <= q.c1; c++)
			edit_style(book, gcol(c), r, brush[(r - q.r0) % bh * bw + (c - q.c0) % bw].st);
	conds_paste(book, &brush_rules, brush_q, book->active, q, 0);
	edit_end(book);
	if (!brush_keep)
		free(brush), brush = NULL;
	refresh();
}

/* ---------- copied, cut and pasted ---------- */

static struct { Cell *c; int h, w, slot, cut, marked; long serial; Rect from, *join; int njoin; char *text; } clip = {.slot = -1};
/* (join: those of its cells that are joined, from its corner) */
static Tab clip_rules;                   /* (its conditional formats: the sheet's it's from) */
static int paste_how;

static int still_cut(void) { return clip.cut && clip.serial == book->serial; }   /* (nothing's been changed since: what was cut is where it was) */
void ants(Rect *q, int *slot) { *q = clip.from, *slot = clip.marked && (!clip.cut || still_cut()) ? clip.slot : -1; }
void ants_off(void)
{
	if (clip.marked)
		clip.marked = 0, clip.cut = 0;
}

void cmds_closed(void)
{
	filter_closed();
	if (name_win)
		ui_close(name_win);
	over_forget();
	free(clip.c), free(clip.text), free(clip.join), free(brush), conds_drop(&clip_rules), conds_drop(&brush_rules);
	clip.c = NULL, clip.text = NULL, clip.join = NULL, clip.njoin = 0, brush = NULL, clip.marked = clip.cut = 0;
}

static int within(const Rect *t, const Rect *q) { return t->r0 >= q->r0 && t->r1 <= q->r1 && t->c0 >= q->c0 && t->c1 <= q->c1; }

/* what was copied, put in to: its joined cells too, as many times over as it goes there (turned: its rows as columns) */
static void joined_there(Rect to, int turned)
{
	int h = turned ? clip.w : clip.h, w = turned ? clip.h : clip.w, n = 0;
	size_t times = (size_t)((to.r1 - to.r0 + 1) / h) * (size_t)((to.c1 - to.c0 + 1) / w);
	Rect *v = grown(NULL, (times * (size_t)clip.njoin + 1) * sizeof *v);
	for (int r = to.r0; r + h - 1 <= to.r1 && clip.njoin; r += h)
		for (int c = to.c0; c + w - 1 <= to.c1; c += w)
			for (int i = 0; i < clip.njoin; i++) {
				Rect m = clip.join[i];
				m = turned ? (Rect){m.c0, m.r0, m.c1, m.r1} : m;
				v[n++] = (Rect){r + m.r0, c + m.c0, r + m.r1, c + m.c1};
			}
	edit_merges(book, book->active, to, v, n);
	free(v);
}

void cmd_copy(int cut)
{
	if (!edit_commit())
		return;
	Rect q = used(chosen());
	size_t n = (size_t)(q.r1 - q.r0 + 1) * (size_t)(q.c1 - q.c0 + 1);
	if (n > 20u << 20)
		return;
	int out = 0;
	for (int r = q.r0; r <= q.r1; r++)
		out += left_out(r) != 0;
	if (out && cut) {
		ui_message(_("Deskpad Sheet"), _("Rows with some between them hidden by the filter can't be cut. Copy them, or show every row first."));
		return;
	}
	free(clip.c), free(clip.text), free(clip.join), over_forget();
	clip.join = grown(NULL, (size_t)(cur()->nmerge + 1) * sizeof *clip.join), clip.njoin = 0;
	for (int i = 0; i < cur()->nmerge && !out; i++) {
		const Rect m = cur()->merge[i];
		if (within(&m, &q))
			clip.join[clip.njoin++] = (Rect){m.r0 - q.r0, m.c0 - q.c0, m.r1 - q.r0, m.c1 - q.c0};
	}
	clip.c = malloc(n * sizeof *clip.c), clip.h = q.r1 - q.r0 + 1 - out, clip.w = q.c1 - q.c0 + 1, clip.slot = book->active, clip.from = q, clip.cut = cut, clip.marked = 1, clip.serial = book->serial;
	conds_drop(&clip_rules), conds_copy(&clip_rules, cur());
	Text t = {0};
	char b[1024];
	for (int r = q.r0, i = 0; clip.c && r <= q.r1; r++) {
		if (left_out(r))
			continue;
		if (i)
			text_add(&t, "\n", 1);
		for (int c = q.c0; c <= q.c1; c++, i++) {
			Cell k = clip.c[i] = book_get(book, gcol(c), r);
			const char *s = b;
			size_t l = (size_t)fmt_value(book, k.v, book->fmt[book->style[k.st].fmt], b, sizeof b, NULL);
			if (k.v.t == T_STR && l >= sizeof b - 1)
				s = book->str[k.v.s], l = book->slen[k.v.s];
			int quote = memchr(s, '\n', l) || memchr(s, '\t', l);
			if (quote)
				text_add(&t, "\"", 1);
			for (size_t j = 0; j < l; j++) {
				if (quote && s[j] == '"')
					text_add(&t, "\"", 1);
				text_add(&t, s + j, 1);
			}
			if (quote)
				text_add(&t, "\"", 1);
			if (c < q.c1)
				text_add(&t, "\t", 1);
		}
	}
	clip.text = t.p ? t.p : strdup("");
	clip_set_text(clip.text);
	refresh();
}

/* the tables wholly within what's cut: they go with it */
static int has_tables(int slot, Rect q)
{
	int some = 0;
	for (int i = 0; i < book->tab[slot]->ntable; i++)
		some |= within(&book->tab[slot]->table[i].q, &q);
	return some;
}
static void tables_moved(int slot, Rect q, int to, int dr, int dc)
{
	Tab *a = book->tab[slot], *b = book->tab[to];
	if (!has_tables(slot, q))
		return;
	edit_tables(book, slot);
	if (to != slot)
		edit_tables(book, to);
	for (int i = 0; i < a->ntable; i++) {
		Table *t = &a->table[i];
		if (!within(&t->q, &q))
			continue;
		t->q.r0 += dr, t->q.r1 += dr, t->q.c0 += dc, t->q.c1 += dc;
		if (to == slot)
			continue;
		if (!(b->table = realloc(b->table, (size_t)(b->ntable + 1) * sizeof *b->table)))
			abort();
		b->table[b->ntable++] = *t;
		memmove(t, t + 1, (size_t)(--a->ntable - i--) * sizeof *t);
	}
}

static void moved_cells(int r, int c)   /* (what was cut, to here: all that reads it goes on reading it) */
{
	Rect q = clip.from;
	int slot = clip.slot, to = book->active, dr = r - q.r0, dc = c - q.c0;
	if (!book->tab[slot] || r + clip.h > ROWS || c + clip.w > COLS)
		return;
	for (int i = 0; i < book->tab[to]->ntable; i++) {   /* (over a part of a table that isn't cut too) */
		const Rect *t = &book->tab[to]->table[i].q;
		if (!(to == slot && within(t, &q)) && has_tables(slot, q) && t->r0 < r + clip.h && t->r1 >= r && t->c0 < c + clip.w && t->c1 >= c) {
			ui_message(_("Deskpad Sheet"), _("A table can't be moved over another one."));
			return;
		}
	}
	edit_begin(book, _("Move"));
	for (int i = 0; i < clip.h * clip.w; i++)
		edit_cell(book, GC(slot, q.c0 + i % clip.w), q.r0 + i / clip.w, (Cell){0});
	for (int s = 0; s < book->nslot; s++)
		for (int cc = 0; book->tab[s] && cc < book->tab[s]->ncol; cc++)
			for (int rr = 0; rr <= book->tab[s]->maxrow; rr++) {
				const Block *b = block_at(book, rr, GC(s, cc));
				if (!b || !b->f) {
					rr |= 255;
					continue;
				}
				uint32_t f = b->f[rr & 255];
				if (!f)
					continue;
				int64_t n = formula_move(book, f - 1, rr, GC(s, cc), rr, GC(s, cc), slot, q, dr, dc, to);
				if (n >= 0 && (uint32_t)n + 1 != f) {
					Cell k = {book_val(book, GC(s, cc), rr), (uint32_t)n + 1, b->st ? b->st[rr & 255] : 0};
					edit_cell(book, GC(s, cc), rr, k);
				}
			}
	for (int i = 0; i < clip.h * clip.w; i++) {   /* (before their tables have moved: what reads those is told where they'll be) */
		Cell k = clip.c[i];
		int cc = i % clip.w, rr = i / clip.w;
		if (k.f) {
			int64_t n = formula_move(book, k.f - 1, q.r0 + rr, GC(slot, q.c0 + cc), r + rr, gcol(c + cc), slot, q, dr, dc, to);
			k.f = n < 0 ? k.f : (uint32_t)n + 1;
		}
		edit_cell(book, gcol(c + cc), r + rr, k);
	}
	places_moved(book, slot, q, dr, dc, to), tables_moved(slot, q, to, dr, dc);
	conds_moved(book, slot, q, dr, dc, to), conds_clear(book, slot, q);
	conds_paste(book, &clip_rules, q, to, (Rect){r, c, r + clip.h - 1, c + clip.w - 1}, 0);
	edit_merges(book, slot, q, NULL, 0), joined_there((Rect){r, c, r + clip.h - 1, c + clip.w - 1}, 0);
	edit_end(book);
	clip.cut = clip.marked = 0;
	choose_rect((Rect){r, c, r + clip.h - 1, c + clip.w - 1});
}

static void pasted(const char *s, size_t len)
{
	if (!s || !len)
		return;
	if (ed.mode) {   /* (into what's being typed: a line of it) */
		size_t n = len;
		while (n && (s[n - 1] == '\n' || s[n - 1] == '\r'))
			n--;
		edit_insert_text(s, (int)n);
		return;
	}
	Rect q = chosen();
	int r = q.r0, c = q.c0, how = paste_how;
	if (clip.c && clip.text && strlen(clip.text) == len && !memcmp(clip.text, s, len)) {   /* (our own: all of it, not only its text) */
		if (still_cut() && !how) {
			moved_cells(r, c);
			return;
		}
		int h = how == 3 ? clip.w : clip.h, w = how == 3 ? clip.h : clip.w, th = q.r1 - q.r0 + 1, tw = q.c1 - q.c0 + 1;
		if (th == ROWS) th = h == cur()->maxrow + 1 ? h : th > 200000 ? (cur()->maxrow + 1 > h ? cur()->maxrow + 1 : h) : th;
		if (tw == COLS) tw = w;
		if (th % h || th < h) th = h;   /* (in all that's chosen, when it goes into it a whole number of times) */
		if (tw % w || tw < w) tw = w;
		Rect one = merged(r, c);
		int in_one = h == 1 && w == 1 && !memcmp(&one, &q, sizeof q);   /* (a cell into joined ones: they stay so, look as it does, and have nothing beneath) */
		th = r + th > ROWS ? ROWS - r : th, tw = c + tw > COLS ? COLS - c : tw;
		edit_begin(book, _("Paste"));
		for (int i = 0; i < th; i++)
			for (int j = 0; j < tw; j++) {
				Cell k = how == 3 ? clip.c[j % w * clip.w + i % h] : clip.c[i % h * clip.w + j % w];
				if (in_one && i + j)
					k.v = (Val){0}, k.f = 0;
				if (how == 2)
					edit_style(book, gcol(c + j), r + i, k.st);
				else if (how == 1)
					edit_value(book, gcol(c + j), r + i, k.v);
				else {
					edit_cell(book, gcol(c + j), r + i, (Cell){k.v, k.f, 0});
					edit_style(book, gcol(c + j), r + i, k.st);
				}
			}
		if (how != 1)   /* (rows its filter left out aren't among them: as if those that are were together) */
			conds_paste(book, &clip_rules, (Rect){clip.from.r0, clip.from.c0, clip.from.r0 + clip.h - 1, clip.from.c1}, book->active, (Rect){r, c, r + th - 1, c + tw - 1}, how == 3);
		if ((!how || how == 3) && !in_one)
			joined_there((Rect){r, c, r + th - 1, c + tw - 1}, how == 3);
		edit_end(book);
		choose_rect((Rect){r, c, r + th - 1, c + tw - 1});
		return;
	}
	Text f = {0};
	int i = 0, j = 0, far = 0;
	const char *p = s, *end = s + len;
	edit_begin(book, _("Paste"));
	while (p < end && r + i < ROWS) {
		f.n = 0;
		text_add(&f, "", 0);
		if (*p == '"' && memchr(p + 1, '"', (size_t)(end - p - 1))) {
			const char *was = p;
			for (p++; p < end; p++) {
				if (*p == '"' && (++p >= end || *p != '"'))
					break;
				text_add(&f, p, 1);
			}
			if (p < end && *p != '\t' && *p != '\n' && *p != '\r')   /* (only a quotation: as it is) */
				p = was, f.n = 0;
		}
		const char *from = p;
		while (p < end && *p != '\t' && *p != '\n')
			p++;
		text_add(&f, from, (size_t)(p - from) - (p > from && p[-1] == '\r'));
		if (c + j < COLS && how != 2) {
			Val v;
			char fm[80];
			if (!f.n)
				v = (Val){0}, *fm = 0;
			else if (!strcmp(book->fmt[own_style(r + i, c + j)->fmt], "@"))   /* (a cell for text: as it's written) */
				v = val_str(book, f.p, f.n), *fm = 0;
			else if (!parse_typed(book, f.p, &v, fm, sizeof fm))
				v = val_str(book, f.p, f.n);
			edit_value(book, gcol(c + j), r + i, v);
			if (*fm && how != 1) {
				Style st = *own_style(r + i, c + j);
				if (!*book->fmt[st.fmt])
					st.fmt = book_fmt(book, fm), edit_style(book, gcol(c + j), r + i, book_style(book, &st));
			}
		}
		far = j > far ? j : far;
		if (p < end && *p == '\t')
			p++, j++;
		else {
			p++;
			if (p < end)
				i++, j = 0;
		}
	}
	free(f.p);
	edit_end(book);
	choose_rect((Rect){r, c, r + i, c + far < COLS ? c + far : COLS - 1});
}

static void got_text(const char *s, size_t n) { s && n ? pasted(s, n) : picture_paste(); }
void paste_others(void)   /* (what every program puts on the clipboard: text, or a picture) */
{
	if (clip_paste_text(got_text) != 0)
		picture_paste();
}

void cmd_paste(int how)
{
	paste_how = how;
	if (ed.mode || how)
		clip_paste_text(pasted);
	else
		over_paste();
}

void cmd_clear(int looks)
{
	Rect q = chosen(), u = used(q);
	if (looks) {
		if (!edit_commit())
			return;
		edit_begin(book, _("Clear Formats"));
		conds_clear(book, book->active, q);
		look((Look){.what = LOOK_ALL}, _("Clear Formats"));
		edit_end(book);
		refresh();
		return;
	}
	edit_begin(book, _("Clear"));
	for (int c = u.c0; c <= u.c1; c++)
		for (int r = u.r0; r <= u.r1; r++) {
			if (!block_at(book, r, gcol(c)))
				r |= 255;
			else if (!left_out(r))
				edit_value(book, gcol(c), r, (Val){0});
		}
	edit_end(book);
	refresh();
}

/* ---------- filled ---------- */

/* the days' and months' names, in the user's language and in English: which one t is, of how many, and the one n on */
static int in_series(const char *t, int n, char *out, size_t max)
{
	static const nl_item first[4] = {DAY_1, ABDAY_1, MON_1, ABMON_1};
	static const char *const en[4] = {"Sunday Monday Tuesday Wednesday Thursday Friday Saturday", "Sun Mon Tue Wed Thu Fri Sat",
	                                  "January February March April May June July August September October November December", "Jan Feb Mar Apr May Jun Jul Aug Sep Oct Nov Dec"};
	for (int set = 0; set < 8; set++) {
		int k = set & 3, count = k < 2 ? 7 : 12;
		char name[12][48];
		const char *p = en[k];
		for (int i = 0; i < count; i++) {
			if (set < 4)
				snprintf(name[i], sizeof name[i], "%s", nl_langinfo(first[k] + i));
			else
				snprintf(name[i], sizeof name[i], "%.*s", (int)strcspn(p, " "), p), p += strcspn(p, " ") + 1;
		}
		for (int i = 0; i < count; i++) {
			char a[64], b[64];
			i18n_fold(t, a, sizeof a), i18n_fold(name[i], b, sizeof b);
			if (!*b || strcmp(a, b))
				continue;
			snprintf(out, max, "%s", name[((i + n) % count + count) % count]);
			int up = isupper((unsigned char)*t) != 0, all = up && isupper((unsigned char)t[1]);
			for (char *q = out; *q && (q == out || all); q++)
				*q = up ? (char)toupper((unsigned char)*q) : (char)tolower((unsigned char)*q);
			return 1;
		}
	}
	return 0;
}

/* dates that are the same day of months so many apart, or the last ones of them: how many; 0: they aren't */
static int months_apart(const Cell *k, int n, int *end)
{
	double off = book->date1904;
	int y, m, d, y2, m2, t, i;
	date_parts(k[0].v.d + off, &y, &m, &d, &t, &t, &t), date_parts(k[1].v.d + off, &y2, &m2, &d, &t, &t, &t);
	int step = (y2 - y) * 12 + m2 - m;
	for (*end = 0; step && *end < 2; ++*end) {
		for (i = 0; i < n && k[i].v.d + off == months_on(k[0].v.d + off, (double)i * step, *end); i++)
			;
		if (i == n)
			return step;
	}
	return 0;
}

/* one row or column of it: n cells there, `many` to make after them (back: before) */
static void fill_line(int gr, int gc, int n, int many, int down, int back)
{
	Cell *k = malloc((size_t)n * sizeof *k);
	int nums = 1, date = 1;
	double stepv = 0;
	for (int i = 0; k && i < n; i++) {
		k[i] = book_get(book, gcol(down ? gc : gc + i), down ? gr + i : gr);
		nums &= k[i].v.t == T_NUM && !k[i].f;
		date &= fmt_is_date(book->fmt[book->style[k[i].st].fmt]) == 1;
	}
	if (!k)
		return;
	double mean = 0;
	int on = 1;
	if (nums && n > 1) {   /* (a line through them: 1, 3 goes on 5, 7) */
		double sx = 0, sy = 0, sxy = 0, sxx = 0;
		for (int i = 0; i < n; i++)
			sx += i, sy += k[i].v.d;
		sx /= n, sy /= n;
		for (int i = 0; i < n; i++)
			sxy += (i - sx) * (k[i].v.d - sy), sxx += (i - sx) * (i - sx);
		stepv = sxy / sxx, mean = sy;
		for (int i = 1; i < n; i++)
			on &= fabs(k[i].v.d - k[i - 1].v.d - stepv) < 1e-9 * (1 + fabs(stepv));
	} else if (nums && date)
		stepv = 1;
	int end = 0, months = nums && date && n > 1 ? months_apart(k, n, &end) : 0;
	for (int j = 0, far = 1; far <= many; far++) {
		int past = back ? -far : n - 1 + far, r = down ? gr + past : gr, c = down ? gc : gc + past;
		if (down && left_out(r))
			continue;
		j++;
		int src = back ? ((n - j) % n + n) % n : (j - 1) % n, to = back ? -j : n - 1 + j, turns = back ? -((j - 1) / n + 1) : (j - 1) / n + 1;
		Cell o = k[src];
		char b[300], t[300];
		if (nums && (n > 1 || date)) {
			double v = k[back ? 0 : n - 1].v.d + (back ? -j : j) * stepv, near = round(v * 1e9) / 1e9;
			if (!on)   /* (from the line itself, unless they're all on it) */
				v = near = mean + stepv * (to - (n - 1) / 2.0);
			o.v = val_num(months ? months_on(k[0].v.d + book->date1904, (double)to * months, end) - book->date1904 : fabs(v) < 1e6 && fabs(stepv) > 1e-6 ? near : v);
		} else if (o.v.t == T_STR && !o.f && book->slen[o.v.s] < 200) {
			const char *s = book->str[o.v.s];
			size_t l = strlen(s), d = l;
			while (d && isdigit((unsigned char)s[d - 1]))
				d--;
			if (in_series(s, turns * n, b, sizeof b))
				o.v = val_str(book, b, strlen(b));
			else if (d < l && l - d < 10) {   /* (Item 1, Item 2...) */
				long v = atol(s + d) + turns * n;
				snprintf(t, sizeof t, "%.*s%0*ld", (int)d, s, s[d] == '0' ? (int)(l - d) : 1, v < 0 ? -v : v);
				o.v = val_str(book, t, strlen(t));
			}
		}
		edit_cell(book, gcol(c), r, (Cell){o.v, o.f, 0});
		edit_style(book, gcol(c), r, o.st);
	}
	free(k);
}

/* the rules too, on as many whole times over as there are, and on what's left */
static void fill_rules(Rect q, Rect to)
{
	Tab was = {0};
	int down = to.r0 != q.r0 || to.r1 != q.r1, n = down ? q.r1 - q.r0 + 1 : q.c1 - q.c0 + 1;
	conds_copy(&was, cur());
	if (to.r1 > q.r1 || to.c1 > q.c1)
		down ? (to.r0 = q.r1 + 1) : (to.c0 = q.c1 + 1), conds_paste(book, &was, q, book->active, to, 0);
	else {
		int left = (down ? q.r0 - to.r0 : q.c0 - to.c0) % n;
		Rect a = to, b = to, part = q;
		down ? (a.r0 += left, a.r1 = q.r0 - 1, b.r1 = to.r0 + left - 1, part.r0 = q.r1 + 1 - left) : (a.c0 += left, a.c1 = q.c0 - 1, b.c1 = to.c0 + left - 1, part.c0 = q.c1 + 1 - left);
		if (a.r0 <= a.r1 && a.c0 <= a.c1)
			conds_paste(book, &was, q, book->active, a, 0);
		if (left)
			conds_paste(book, &was, part, book->active, b, 0);
	}
	conds_drop(&was);
}

void cmd_fill(Rect q, Rect to)
{
	edit_begin(book, _("Fill"));
	if (to.r0 != q.r0 || to.r1 != q.r1)
		for (int c = q.c0; c <= q.c1; c++)
			to.r1 > q.r1 ? fill_line(q.r0, c, q.r1 - q.r0 + 1, to.r1 - q.r1, 1, 0) : fill_line(q.r0, c, q.r1 - q.r0 + 1, q.r0 - to.r0, 1, 1);
	else
		for (int r = q.r0; r <= q.r1; r++)
			to.c1 > q.c1 ? fill_line(r, q.c0, q.c1 - q.c0 + 1, to.c1 - q.c1, 0, 0) : fill_line(r, q.c0, q.c1 - q.c0 + 1, q.c0 - to.c0, 0, 1);
	fill_rules(q, to);
	edit_end(book);
	choose_rect(to);
}

void cmd_fill_way(int right)   /* (Ctrl+D, Ctrl+R: as the first of them; one alone, as the one before it) */
{
	if (!edit_commit())
		return;
	Rect q = used(chosen());
	int r0 = q.r0, c0 = q.c0;
	if (right ? q.c0 == q.c1 : q.r0 == q.r1)
		right ? c0-- : r0--;
	if (r0 < 0 || c0 < 0)
		return;
	edit_begin(book, right ? _("Fill Right") : _("Fill Down"));
	for (int r = right ? q.r0 : r0 + 1; r <= q.r1; r++)
		for (int c = right ? c0 + 1 : q.c0; c <= q.c1 && !left_out(r); c++) {
			Cell k = book_get(book, gcol(right ? c0 : c), right ? r : r0);
			edit_cell(book, gcol(c), r, (Cell){k.v, k.f, 0});
			edit_style(book, gcol(c), r, k.st);
		}
	fill_rules(right ? (Rect){q.r0, c0, q.r1, c0} : (Rect){r0, q.c0, r0, q.c1}, (Rect){right ? q.r0 : r0, right ? c0 : q.c0, q.r1, q.c1});
	edit_end(book);
	refresh();
}

/* ---------- rows, columns, joined cells ---------- */

void cmd_insert(int rows, int out)
{
	if (!edit_commit())
		return;
	Rect q = chosen();
	int at = rows ? q.r0 : q.c0, n = rows ? q.r1 - q.r0 + 1 : q.c1 - q.c0 + 1;
	if (n >= (rows ? ROWS : COLS))
		return;
	if (!out && over_end(book, book->active, rows, at, n)) {
		ui_message(_("Deskpad Sheet"), _("There's something in the sheet's last rows or columns, and it would be pushed off its end. Clear or move it first."));
		return;
	}
	ants_off();
	int some = 0;
	for (int r = q.r0; rows && out && r <= q.r1 && r < cur()->nhid; r++)
		some |= left_out(r);
	if (some) {   /* (only those seen) */
		edit_begin(book, _("Delete Rows"));
		Cut *cut = malloc((size_t)n * sizeof *cut);
		int k = 0;
		for (int r = q.r0; cut && r <= q.r1; r++)
			if (left_out(r))
				;
			else if (k && cut[k - 1].at + cut[k - 1].n == r)
				cut[k - 1].n++;
			else
				cut[k++] = (Cut){.at = r, .n = 1};
		if (k)
			edit_remove(book, book->active, 1, cut, k);
		free(cut);
		edit_end(book);
		refresh();
		return;
	}
	edit_begin(book, rows ? out ? _("Delete Rows") : _("Insert Rows") : out ? _("Delete Columns") : _("Insert Columns"));
	edit_insert(book, book->active, rows, at, out ? -n : n);
	if (!out && at)   /* (as the one before it looks) */
		for (int i = 0; i < n && n < 1000; i++)
			for (int k = 0; k <= (rows ? cur()->maxcol : cur()->maxrow) && k < 100000; k++) {
				int r = rows ? at + i : k, c = rows ? k : at + i;
				uint16_t st = book_get(book, gcol(rows ? c : at - 1), rows ? at - 1 : r).st;
				if (st > 1)
					edit_style(book, gcol(c), r, st);
			}
	if (!out && at) {
		Tab was = {0};
		conds_copy(&was, cur());
		conds_paste(book, &was, rows ? (Rect){at - 1, 0, at - 1, COLS - 1} : (Rect){0, at - 1, ROWS - 1, at - 1}, book->active, rows ? (Rect){at, 0, at + n - 1, COLS - 1} : (Rect){0, at, ROWS - 1, at + n - 1}, 0);
		conds_drop(&was);
	}
	edit_end(book);
	refresh();
}

static struct { Rect q; int slot; } merging;
static void merge_now(int yes, void *arg)   /* (arg: how the book was when it was asked) */
{
	if (!yes || (intptr_t)arg != book->serial)
		return;
	if (book->active != merging.slot)
		sheet_go(merging.slot);
	Rect q = merging.q;
	Tab *t = cur();
	int r0 = q.r0, c0 = q.c0, found = 0;
	for (int r = q.r0; r <= q.r1 && !found; r++)
		for (int c = q.c0; c <= q.c1 && !found; c++)
			if (book_val(book, gcol(c), r).t)
				r0 = r, c0 = c, found = 1;
	edit_begin(book, _("Merge Cells"));
	Cell k = book_get(book, gcol(c0), r0);
	for (int r = q.r0; r <= q.r1; r++)
		for (int c = q.c0; c <= q.c1; c++)
			edit_value(book, gcol(c), r, (Val){0});
	Style s = book->style[k.st];
	s.h = H_CENTER;
	if (k.f && (r0 != q.r0 || c0 != q.c0)) {   /* (it goes on reading the same cells) */
		int64_t f = formula_move(book, k.f - 1, r0, gcol(c0), q.r0, gcol(q.c0), book->active, (Rect){0, 0, -1, -1}, 0, 0, book->active);
		k.f = f < 0 ? k.f : (uint32_t)f + 1;
	}
	edit_cell(book, gcol(q.c0), q.r0, (Cell){k.v, k.f, 0});
	edit_style(book, gcol(q.c0), q.r0, book_style(book, &s));
	edit_tab(book, book->active);
	int n = 0;
	for (int i = 0; i < t->nmerge; i++) {
		Rect m = t->merge[i];
		if (m.r1 < q.r0 || m.r0 > q.r1 || m.c1 < q.c0 || m.c0 > q.c1)
			t->merge[n++] = m;
	}
	if (!(t->merge = realloc(t->merge, (size_t)(n + 1) * sizeof *t->merge)))
		abort();
	t->merge[n] = q, t->nmerge = n + 1;
	edit_end(book);
	choose_rect(q);
}

void cmd_merge(void)
{
	if (!edit_commit())
		return;
	Tab *t = cur();
	Rect q = chosen();
	int n = 0, cut = 0, some = 0;
	for (int i = 0; i < t->nmerge; i++)
		cut |= t->merge[i].r0 >= q.r0 && t->merge[i].r1 <= q.r1 && t->merge[i].c0 >= q.c0 && t->merge[i].c1 <= q.c1;
	if (cut) {   /* (joined already: apart) */
		edit_begin(book, _("Split Cells"));
		edit_tab(book, book->active);
		for (int i = 0; i < t->nmerge; i++)
			if (!(t->merge[i].r0 >= q.r0 && t->merge[i].r1 <= q.r1 && t->merge[i].c0 >= q.c0 && t->merge[i].c1 <= q.c1))
				t->merge[n++] = t->merge[i];
		t->nmerge = n;
		edit_end(book);
		refresh();
		return;
	}
	if ((q.r0 == q.r1 && q.c0 == q.c1) || q.r1 == ROWS - 1 || q.c1 == COLS - 1 || (int64_t)(q.r1 - q.r0 + 1) * (q.c1 - q.c0 + 1) > 1000000)
		return;
	for (int r = q.r0; r <= q.r1; r++)
		for (int c = q.c0; c <= q.c1; c++)
			some += book_val(book, gcol(c), r).t != T_EMPTY;
	merging.q = q, merging.slot = book->active;
	if (some > 1)
		ui_confirm(_("Deskpad Sheet"), _("Only what the first of these cells has is kept when they're merged. Merge them?"), "dialog-warning", _("Yes"), _("No"), merge_now, (void *)(intptr_t)book->serial);
	else
		merge_now(1, (void *)(intptr_t)book->serial);
}

/* ---------- pivot tables ---------- */

static struct { long serial; int slot, at; } fresh;   /* (what was asked about: the book as it was, which table) */

static void refreshed(int slot, int at, int over);
static void over_them(int yes, void *arg)
{
	(void)arg;
	if (yes && fresh.serial == book->serial && !ed.mode)
		refreshed(fresh.slot, fresh.at, 1);
}

static void refreshed(int slot, int at, int over)
{
	Refreshed r = pivots_refresh(book, slot, at, over);
	char t[4000];
	if (r.asks) {
		fresh.serial = book->serial, fresh.slot = slot, fresh.at = at;
		snprintf(t, sizeof t, "%s\n\n%.3000s", _("There's already something in the cells these pivot tables would grow over. Replace it?"), r.text.p);
		ui_confirm(_("Deskpad Sheet"), t, "dialog-warning", _("Yes"), _("No"), over_them, NULL);
	} else {
		if (r.left) {
			snprintf(t, sizeof t, "%s\n\n%.3000s", _("These pivot tables can't be refreshed, and were left as they were:"), r.text.p);
			ui_message(_("Deskpad Sheet"), t);
		}
		ants_off();
		refresh();
	}
	free(r.text.p);
}

void cmd_refresh(int all)
{
	if (!edit_commit())
		return;
	int at = all ? -1 : pivot_at(book, book->active, cur()->r, cur()->c);
	if (all ? pivots_here(book) : at >= 0)
		refreshed(book->active, at, 0);
}

/* ---------- sorted ---------- */

typedef struct { Val v; int r; } SortRow;
static int sort_down;
static int by_value(const void *a, const void *b)
{
	const SortRow *p = a, *q = b;
	const Val x = p->v, y = q->v;
	int ra = p->r, rb = q->r, c;
	if (!x.t || !y.t)   /* (empty ones last, either way) */
		return x.t ? -1 : y.t ? 1 : ra - rb;
	if (x.t != y.t)
		c = x.t - y.t;
	else if (x.t == T_NUM)
		c = (x.d > y.d) - (x.d < y.d);
	else if (x.t == T_STR)
		c = x.s == y.s ? 0 : i18n_natural(book->str[x.s], book->str[y.s]);
	else
		c = (int)x.s - (int)y.s;
	return c ? sort_down ? -c : c : ra - rb;
}

static int filled(int r, int c0, int c1)
{
	for (int c = c0; c <= c1; c++)
		if (book_val(book, gcol(c), r).t)
			return 1;
	return 0;
}

Rect table_at(int r, int c)
{
	Rect q = {r, c, r, c};
	for (int again = 1; again;) {
		Rect was = q;
		while (q.r0 > 0 && filled(q.r0 - 1, q.c0 ? q.c0 - 1 : 0, q.c1 + 1 < COLS ? q.c1 + 1 : q.c1)) q.r0--;
		while (q.r1 < ROWS - 1 && filled(q.r1 + 1, q.c0 ? q.c0 - 1 : 0, q.c1 + 1 < COLS ? q.c1 + 1 : q.c1)) q.r1++;
		for (int side = 0; side < 2; side++)
			for (int k = side ? q.c1 + 1 : q.c0 - 1; k >= 0 && k < COLS; k += side ? 1 : -1) {
				int any = 0;
				for (int i = q.r0; i <= q.r1 && !any; i++)
					any = book_val(book, gcol(k), i).t != T_EMPTY;
				if (!any)
					break;
				side ? (q.c1 = k) : (q.c0 = k);
			}
		again = memcmp(&was, &q, sizeof q) != 0;
	}
	return q;
}

static struct { Rect q, all; int key, down, slot; } sorting;   /* (what's to be sorted; with what's beside it; by which column) */

static void sort_rows(Rect q, int whole)
{
	Tab *t = cur();
	int key = sorting.key, n = q.r1 - q.r0 + 1, w = q.c1 - q.c0 + 1;
	for (int i = 0; i < t->nmerge; i++)
		if (!(t->merge[i].r1 < q.r0 || t->merge[i].r0 > q.r1 || t->merge[i].c1 < q.c0 || t->merge[i].c0 > q.c1)) {
			ui_message(_("Deskpad Sheet"), _("Cells that are merged can't be sorted. Split them first."));
			return;
		}
	if (n < 2 || (size_t)n * (size_t)w > 20u << 20)
		return;
	Cell *all = malloc((size_t)n * (size_t)w * sizeof *all);
	SortRow *row = malloc((size_t)n * sizeof *row);
	if (!all || !row) {
		free(all), free(row);
		return;
	}
	for (int i = 0; i < n; i++) {
		row[i].v = book_val(book, gcol(key), q.r0 + i), row[i].r = i;
		for (int c = 0; c < w; c++)
			all[i * w + c] = book_get(book, gcol(q.c0 + c), q.r0 + i);
	}
	sort_down = sorting.down;
	qsort(row, (size_t)n, sizeof *row, by_value);
	edit_begin(book, _("Sort"));
	for (int i = 0; i < n; i++)
		for (int c = 0; c < w && row[i].r != i; c++) {
			Cell k = all[row[i].r * w + c];
			edit_cell(book, gcol(q.c0 + c), q.r0 + i, (Cell){k.v, k.f, 0});
			edit_style(book, gcol(q.c0 + c), q.r0 + i, k.st);
		}
	if (t->filtered && t->nfc)
		edit_hidden(book, book->active), filter_run(book, book->active);
	edit_end(book);
	free(all), free(row);
	whole ? refresh() : choose_rect(q);
}

static Rect without_headings(Rect q, int key)   /* (words on top of numbers, or that look otherwise: they stay there) */
{
	int words = 1, other = 0;
	if (q.r1 <= q.r0)
		return q;
	for (int c = q.c0; c <= q.c1; c++) {
		int t = book_val(book, gcol(c), q.r0).t;
		words &= t == T_STR || t == T_EMPTY, other |= book_val(book, gcol(c), q.r0 + 1).t == T_NUM;
	}
	other |= !looks_same(book, book_get(book, gcol(key), q.r0).st, book_get(book, gcol(key), q.r0 + 1).st);
	q.r0 += words && other;
	return q;
}

static void sort_answer(int all, void *arg)
{
	if ((intptr_t)arg != book->serial)
		return;
	if (book->active != sorting.slot)
		sheet_go(sorting.slot);
	sort_rows(all ? sorting.all : sorting.q, 0);
}

void cmd_sort(int down)
{
	if (!edit_commit())
		return;
	const Tab *t = cur();
	Rect q = used(chosen()), near;
	sorting.key = t->c, sorting.down = down, sorting.slot = book->active;
	const Table *k = table_in(t, q.r0, q.c0);
	if (t->filtered && q.r0 >= t->filter.r0 && q.r1 <= t->filter.r1 && q.c0 >= t->filter.c0 && q.c1 <= t->filter.c1) {   /* (in a filtered table: all of it, its headings aside) */
		q = t->filter, q.r0++;
		sort_rows(q, 1);
		return;
	}
	if (k && within(&q, &k->q)) {   /* (in a table: its headings and its totals stay) */
		q = k->q, q.r0 += k->head, q.r1 -= k->total;
		sort_rows(q, 1);
		return;
	}
	if (q.r0 == q.r1 && q.c0 == q.c1) {
		sort_rows(without_headings(table_at(q.r0, q.c0), t->c), 0);
		return;
	}
	int r = q.r0;
	while (r < q.r1 && !book_val(book, gcol(t->c), r).t)
		r++;
	near = table_at(r, t->c);
	sorting.q = without_headings(q, t->c), sorting.all = sorting.q;
	sorting.all.c0 = near.c0 < q.c0 ? near.c0 : q.c0, sorting.all.c1 = near.c1 > q.c1 ? near.c1 : q.c1;
	if (q.r1 > q.r0 && (sorting.all.c0 < q.c0 || sorting.all.c1 > q.c1))
		ui_confirm(_("Sort"), _("There's more in the columns beside these. Sort it with them, so that each row stays together?"), "dialog-question", _("Yes"), _("No"), sort_answer, (void *)(intptr_t)book->serial);
	else
		sort_rows(sorting.q, 0);
}

/* ---------- a sum, panes ---------- */

void cmd_sum(const char *name)
{
	int f = fn_find(name, strlen(name));
	const char *fn = f < 0 ? name : fn_name(f, D_LOCAL);
	char b[128], a[16], z[16];
	if (ed.mode) {
		if (*ed.t == '=')
			snprintf(b, sizeof b, "%s(", fn), edit_insert_text(b, (int)strlen(b));
		return;
	}
	Tab *t = cur();
	Rect q = used(chosen());
	if (q.r1 > q.r0 || q.c1 > q.c0) {   /* (chosen with their totals' place, or without: beneath each column, or at the end of a row) */
		int across = q.r0 == q.r1, last = 1;
		for (int k = across ? q.r0 : q.c0; k <= (across ? q.r1 : q.c1); k++)
			last &= !book_val(book, gcol(across ? q.c1 : k), across ? k : q.r1).t;
		int end = (across ? q.c1 : q.r1) - last, to = end + 1;
		for (int full = 1; full && to < (across ? COLS : ROWS);) {   /* (the first with room for all of them) */
			full = 0;
			for (int k = across ? q.r0 : q.c0; k <= (across ? q.r1 : q.c1); k++)
				full |= book_val(book, gcol(across ? to : k), across ? k : to).t != T_EMPTY;
			to += full;
		}
		if (to >= (across ? COLS : ROWS))
			return;
		edit_begin(book, _("Sum"));
		for (int k = across ? q.r0 : q.c0; k <= (across ? q.r1 : q.c1); k++) {
			cell_name(a, sizeof a, across ? k : q.r0, across ? q.c0 : k), cell_name(z, sizeof z, across ? k : end, across ? end : k);
			snprintf(b, sizeof b, "=%s(%s:%s)", fn, a, z);
			edit_type(book->active, across ? k : to, across ? to : k, b);
		}
		edit_end(book);
		across ? (q.c1 = to) : (q.r1 = to);
		choose_rect(q);
		return;
	}
	int r = t->r - 1, c = t->c - 1, r0, c0;   /* (the numbers above it, else before it; one gap allowed) */
	if (r >= 0 && !book_val(book, gcol(t->c), r).t && r > 0 && book_val(book, gcol(t->c), r - 1).t == T_NUM)
		r--;
	for (r0 = r; r0 >= 0 && book_val(book, gcol(t->c), r0).t == T_NUM; r0--)
		;
	for (c0 = c; c0 >= 0 && book_val(book, gcol(c0), t->r).t == T_NUM; c0--)
		;
	if (r0 < r)
		cell_name(a, sizeof a, r0 + 1, t->c), cell_name(z, sizeof z, r, t->c);
	else if (c0 < c)
		cell_name(a, sizeof a, t->r, c0 + 1), cell_name(z, sizeof z, t->r, c);
	else {
		snprintf(b, sizeof b, "=%s(", fn);
		edit_begin_typing(b, (int)strlen(b));
		return;
	}
	snprintf(b, sizeof b, "=%s(%s:%s)", fn, a, z);
	edit_begin_typing(b, (int)strlen(b));
}

void cmd_freeze(void)
{
	if (!edit_commit())
		return;
	Tab *t = cur();
	if (t->frow || t->fcol)
		t->frow = t->fcol = 0;
	else if (t->r || t->c) {   /* (what's above it and before it, from what's in sight) */
		t->frow = t->r - t->top < 60 ? t->r : 0, t->fcol = t->c - t->left < 30 ? t->c : 0;
		t->frow = t->frow > 60 ? 0 : t->frow, t->fcol = t->fcol > 30 ? 0 : t->fcol;
		t->top = t->frow, t->left = t->fcol;
	} else
		t->frow = 1, t->top = 1;
	book_touched(book);
	refresh();
}

/* ---------- found and replaced ---------- */

static UiWindow *find_win;
static Widget *find_what, *find_with, *find_case, *find_all, *find_whole;
static char find_last[512], with_last[512];

static const char *found_in(const char *t, const char *w, int whole, int cased, size_t *n)   /* (n: how long it is there: a letter's other case can take more bytes, or fewer) */
{
	const char *te = t + strlen(t), *we = w + strlen(w);
	for (int a, b, l;; t += letter_at(t, te, &a)) {
		const char *p = t, *q = w;
		for (; p < te && q < we; p += l) {
			l = letter_at(p, te, &a);
			int k = letter_at(q, we, &b);
			if (a != b && (cased || towlower((wint_t)a) != towlower((wint_t)b)))
				break;
			q += k;
		}
		if (q == we && (!whole || p == te)) {
			*n = (size_t)(p - t);
			return t;
		}
		if (whole || t == te)
			return NULL;
	}
}

static int cell_has(int slot, int r, int c, const char *w)
{
	Cell k = book_get(book, GC(slot, c), r);
	char b[1024];
	if (!k.v.t && !k.f)
		return 0;
	int cased = find_case && find_case->value, whole = find_whole && find_whole->value;
	size_t n;
	const char *t = b;
	if (k.v.t == T_STR)
		t = book->str[k.v.s];
	else
		fmt_value(book, k.v, book->fmt[book->style[k.st].fmt], b, sizeof b, NULL);
	if (found_in(t, w, whole, cased, &n))
		return 1;
	char *s = cell_source(slot, r, c);
	int hit = found_in(s, w, whole, cased, &n) != NULL;
	free(s);
	return hit;
}

void cmd_find_next(void)
{
	if (find_what)
		setf(find_last, sizeof find_last, "%s", find_what->text);
	if (!*find_last) {
		cmd_find(0);
		return;
	}
	if (!edit_commit())
		return;
	int all = find_all && find_all->value, at = 0;
	for (int i = 0; i < book->ntab; i++)
		at = book->order[i] == book->active ? i : at;
	const Tab *t = cur();
	int r = t->r, c = t->c + 1, n = all ? book->ntab : 1;
	for (int k = 0; k <= n; k++) {   /* (from here to its end, the other sheets, and here again from the start) */
		int slot = book->order[(at + k) % book->ntab];
		slot = all ? slot : book->active;
		const Tab *q = book->tab[slot];
		if (q->hidden)
			continue;
		if (k)
			r = 0, c = 0;
		for (; r <= q->maxrow; r++, c = 0) {
			if (!c && !(r & 255) && !rows_used(q, r >> 8)) {
				r |= 255;
				continue;
			}
			for (; c <= q->maxcol; c++)
				if (cell_has(slot, r, c, find_last)) {
					if (slot != book->active)
						sheet_go(slot);
					choose(r, c, 0);
					if (find_win) {
						int x, y, w, h;
						cell_rect((Rect){r, c, r, c}, &x, &y, &w, &h), works_aside(find_win, win, x, y, w, h);
					}
					return;
				}
		}
	}
	ui_message(_("Deskpad Sheet"), _("The text wasn't found."));
}

static int replace_in(int slot, int r, int c)
{
	char *s = cell_source(slot, r, c);
	int cased = find_case->value, whole = find_whole->value, n = 0;
	size_t l;
	Text o = {0};
	const char *p = s, *q;
	text_add(&o, "", 0);
	while (*p && (q = found_in(p, find_last, whole, cased, &l))) {
		text_add(&o, p, (size_t)(q - p)), text_add(&o, with_last, strlen(with_last));
		p = q + l, n++;
		if (whole)
			break;
	}
	text_add(&o, p, strlen(p));
	if (n)
		n = edit_type(slot, r, c, o.p);
	free(o.p), free(s);
	return n;
}

static void replace(Widget *w)
{
	(void)w;
	Tab *t = cur();
	setf(find_last, sizeof find_last, "%s", find_what->text), setf(with_last, sizeof with_last, "%s", find_with->text);
	if (*find_last && edit_commit() && cell_has(book->active, t->r, t->c, find_last)) {
		edit_begin(book, _("Replace"));
		replace_in(book->active, t->r, t->c);
		edit_end(book);
	}
	cmd_find_next();
}

static void replace_all(Widget *w)
{
	(void)w;
	int n = 0;
	setf(find_last, sizeof find_last, "%s", find_what->text), setf(with_last, sizeof with_last, "%s", find_with->text);
	if (!*find_last || !edit_commit())
		return;
	edit_begin(book, _("Replace All"));
	for (int i = 0; i < book->ntab; i++) {
		int slot = book->order[i];
		const Tab *t = book->tab[slot];
		if (slot != book->active && !find_all->value)
			continue;
		for (int c = 0; c <= t->maxcol; c++)
			for (int r = 0; r <= t->maxrow; r++) {
				if (!block_at(book, r, GC(slot, c)))
					r |= 255;
				else if (cell_has(slot, r, c, find_last))
					n += replace_in(slot, r, c);
			}
	}
	edit_end(book);
	refresh();
	char b[128];
	snprintf(b, sizeof b, P_("%d cell was changed.", "%d cells were changed.", n), n);
	ui_message(_("Deskpad Sheet"), n ? b : _("The text wasn't found."));
}

static void find_gone(UiWindow *w)
{
	(void)w;
	setf(find_last, sizeof find_last, "%s", find_what->text);
	find_win = NULL, find_what = find_with = find_case = find_all = find_whole = NULL;
}
static void find_click(Widget *w) { (void)w, cmd_find_next(); }

void cmd_find(int rep)
{
	if (find_win && rep && !find_with)
		ui_close(find_win);
	if (find_win) {
		XRaiseWindow(ui_display(), find_win->xwin);
		return;
	}
	const char *lab[2] = {_("Find what:"), _("Replace with:")}, *but[3] = {_("Find Next"), _("Replace"), _("Replace All")}, *opt[3] = {_("Match case"), _("Whole cell"), _("All the sheets")};
	int lw = 0, bw = 75, y = 12;
	for (int i = 0; i <= rep; i++)
		lw = ui_text_w(lab[i], 0) > lw ? ui_text_w(lab[i], 0) : lw;
	for (int i = 0; i < (rep ? 3 : 1); i++)
		bw = ui_text_w(but[i], 0) + 16 > bw ? ui_text_w(but[i], 0) + 16 : bw;
	int ow = 0;
	for (int i = 0; i < 3; i++)
		ow = ui_text_w(opt[i], 0) + 24 > ow ? ui_text_w(opt[i], 0) + 24 : ow;
	int ew = 210, w = 12 + lw + 8 + (ew > ow ? ew : ow) + 12 + bw + 12;
	find_win = ui_window(rep ? _("Replace") : _("Find"), w, (rep ? 66 : 40) + 3 * 20 + 6, 1);
	if (!find_win)
		return;
	find_win->on_destroy = find_gone;
	ui_add(find_win, UI_LABEL, 12, y + 3, lw + 4, 16, lab[0]);
	find_what = ui_add(find_win, UI_EDIT, 20 + lw, y, w - lw - 44 - bw, 21, find_last);
	find_what->on_activate = find_click;
	if (rep) {
		ui_add(find_win, UI_LABEL, 12, y + 29, lw + 4, 16, lab[1]);
		find_with = ui_add(find_win, UI_EDIT, 20 + lw, y + 26, w - lw - 44 - bw, 21, with_last);
	}
	int oy = rep ? 66 : 40;
	Widget **o[3] = {&find_case, &find_whole, &find_all};
	for (int i = 0; i < 3; i++)
		*o[i] = ui_add(find_win, UI_CHECK, 20 + lw, oy + i * 20, ow, 18, opt[i]);
	void (*run[3])(Widget *) = {find_click, replace, replace_all};
	for (int i = 0; i < (rep ? 3 : 1); i++) {
		Widget *b = ui_add(find_win, UI_BUTTON, w - bw - 12, 11 + i * 27, bw, 23, but[i]);
		b->on_change = run[i], b->is_default = !i;
	}
	find_win->focus = find_what;
	ui_show(find_win);
}

/* ---------- the sheets ---------- */

static int menu_slot;

static void new_name(char *b, size_t n, const char *like)
{
	for (int i = like ? 2 : 1; i < 2000; i++) {
		if (like)
			snprintf(b, n, "%.80s (%d)", like, i);
		else
			snprintf(b, n, "%s%d", _("Sheet"), i);
		if (book_find_tab(book, b, strlen(b)) < 0)
			return;
	}
}

static int place_of(int slot)
{
	for (int i = 0; i < book->ntab; i++)
		if (book->order[i] == slot)
			return i;
	return -1;
}

void tab_add(void)
{
	char b[128];
	new_name(b, sizeof b, NULL);
	edit_begin(book, _("Insert Sheet"));
	int s = edit_add_tab(book, b, place_of(book->active) + 1, -1);
	edit_end(book);
	if (s >= 0)
		sheet_go(s);
}

static Widget *name_e;
static int name_slot;
static void name_gone(UiWindow *w) { (void)w, name_win = NULL; }
static void name_done(Widget *w)
{
	(void)w;
	char b[128];
	snprintf(b, sizeof b, "%.100s", name_e->text);
	int s = book_find_tab(book, b, strlen(b)), bad = !*b || strpbrk(b, "[]*?:/\\") || *b == '\'';
	if (bad || (s >= 0 && s != name_slot)) {
		ui_message(_("Rename Sheet"), bad ? _("A sheet's name can't be empty or have any of these in it: [ ] * ? : / \\") : _("There's a sheet with that name already."));
		return;
	}
	if (book->tab[name_slot] && strcmp(b, book->tab[name_slot]->name)) {
		edit_begin(book, _("Rename Sheet"));
		edit_tab_looks(book, name_slot, b, book->tab[name_slot]->color, book->tab[name_slot]->hidden);
		edit_end(book);
	}
	ui_close(name_win);
	refresh();
}
static void name_no(Widget *w) { ui_close(w->win); }

void tab_rename(int slot)
{
	if (name_win)
		return;
	name_slot = slot;
	const char *ok = _("OK"), *no = _("Cancel");
	int lw = ui_text_w(_("Name:"), 0);
	if (!(name_win = ui_window(_("Rename Sheet"), 300, 84, 1)))
		return;
	name_win->on_destroy = name_gone;
	ui_add(name_win, UI_LABEL, 12, 17, lw + 4, 16, _("Name:"));
	name_e = ui_add(name_win, UI_EDIT, 22 + lw, 14, 300 - lw - 34, 21, book->tab[slot]->name);
	name_e->on_activate = name_done;
	Widget *b = ui_add(name_win, UI_BUTTON, 300 - 12 - 75 - 6 - 75, 50, 75, 23, ok);
	b->on_change = name_done, b->is_default = 1;
	b = ui_add(name_win, UI_BUTTON, 300 - 12 - 75, 50, 75, 23, no);
	b->on_change = name_no, b->is_cancel = 1;
	ui_edit_select(name_e, 0, (int)strlen(name_e->text));
	name_win->focus = name_e;
	ui_show(name_win);
}

static void *which(int slot) { return (void *)(intptr_t)(book->id * TABS_MAX + slot); }   /* (this sheet of this book: for what's answered later) */
static void tab_gone(int yes, void *arg)
{
	if (!yes || (intptr_t)arg / TABS_MAX != book->id)
		return;
	int gone = (int)((intptr_t)arg % TABS_MAX), at = place_of(gone), seen = 0, next = -1;
	for (int i = 0; i < book->ntab; i++)
		if (book->order[i] != gone && !book->tab[book->order[i]]->hidden)
			seen++, next = i < at || next < 0 || place_of(next) < at ? book->order[i] : next;
	if (at < 0 || !seen)
		return;
	ants_off();
	edit_begin(book, _("Delete Sheet"));
	edit_remove_tab(book, gone);
	if (book->active == gone)
		book->active = next;
	edit_end(book);
	sheet_go(book->active);
}

static intptr_t coloring;
static void tab_colored(int c)
{
	int slot = (int)(coloring % TABS_MAX);
	const Tab *t = coloring / TABS_MAX == book->id ? book->tab[slot] : NULL;
	if (!t)
		return;
	edit_begin(book, _("Tab Color"));
	edit_tab_looks(book, slot, t->name, c < 0 ? 0 : 0xff000000u | (uint32_t)c, t->hidden);
	edit_end(book);
	refresh();
}

enum { TM_ADD = 1, TM_NAME, TM_COPY, TM_DEL, TM_LEFT, TM_RIGHT, TM_COLOR, TM_HIDE, TM_SHOW };
static void tab_chosen(UiWindow *uw, int id)
{
	int s = menu_slot, at = place_of(s);
	Tab *t = book->tab[s];
	char b[128];
	switch (id) {
	case TM_ADD: tab_add(); break;
	case TM_NAME: tab_rename(s); break;
	case TM_COPY:
		new_name(b, sizeof b, t->name);
		edit_begin(book, _("Copy Sheet"));
		s = edit_add_tab(book, b, at + 1, s);
		edit_end(book);
		if (s >= 0)
			sheet_go(s);
		break;
	case TM_DEL:
		if (t->maxrow < 0)
			tab_gone(1, which(s));
		else
			ui_confirm(_("Delete Sheet"), _("Delete this sheet and all that's in it?"), "dialog-warning", _("Yes"), _("No"), tab_gone, which(s));
		break;
	case TM_LEFT: case TM_RIGHT: {
		int to = at + (id == TM_LEFT ? -1 : 1);
		if (to < 0 || to >= book->ntab)
			break;
		edit_begin(book, _("Move Sheet"));
		edit_order(book);
		book->order[at] = book->order[to], book->order[to] = s;
		edit_end(book);
		sheet_go(s);
		break;
	}
	case TM_COLOR: coloring = (intptr_t)which(s), palette_open(uw, 90, uw->h, _("None"), t->color ? (int)(t->color & 0xffffff) : -1, tab_colored); break;
	case TM_HIDE: {
		int next = -1;
		for (int i = 0; i < book->ntab; i++)
			if (book->order[i] != s && !book->tab[book->order[i]]->hidden)
				next = book->order[i];
		if (next < 0)
			break;
		edit_begin(book, _("Hide Sheet"));
		edit_tab_looks(book, s, t->name, t->color, 1);
		edit_end(book);
		sheet_go(next);
		break;
	}
	case TM_SHOW:
		edit_begin(book, _("Show Sheets"));
		for (int i = 0; i < book->ntab; i++) {
			const Tab *q = book->tab[book->order[i]];
			if (q->hidden)
				edit_tab_looks(book, book->order[i], q->name, q->color, 0);
		}
		edit_end(book);
		refresh();
		break;
	default: break;
	}
}

void tab_menu(int slot, int x, int y)
{
	int hidden = 0, seen = 0, at = place_of(slot);
	if (!edit_commit())
		return;
	for (int i = 0; i < book->ntab; i++)
		book->tab[book->order[i]]->hidden ? hidden++ : seen++;
	menu_slot = slot;
	sheet_go(slot);
	const UiMenuItem m[] = {{.label = _("Insert Sheet"), .id = TM_ADD}, {.label = _("Rename..."), .id = TM_NAME}, {.label = _("Copy Sheet"), .id = TM_COPY},
	                        {.label = _("Delete Sheet"), .id = TM_DEL, .disabled = seen < 2}, {.separator = 1}, {.label = _("Move Left"), .id = TM_LEFT, .disabled = !at},
	                        {.label = _("Move Right"), .id = TM_RIGHT, .disabled = at == book->ntab - 1}, {.separator = 1}, {.label = _("Tab Color..."), .id = TM_COLOR},
	                        {.label = _("Hide Sheet"), .id = TM_HIDE, .disabled = seen < 2}, {.label = _("Show Hidden Sheets"), .id = TM_SHOW, .disabled = !hidden}};
	ui_menu(win, m, sizeof m / sizeof *m, x, y - ui_menu_height(m, sizeof m / sizeof *m), tab_chosen);
}
