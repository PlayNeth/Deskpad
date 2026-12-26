/* What's being typed: in the cell and up in the formula bar at once, its references in colours, pointed at with the
 * arrows or the mouse; the functions that begin as the word does; and it all put in the cell. */
#include "../../common/i18n.h"
#include "functions.h"
#include "sheet.h"
#include "util.h"

#include <X11/keysym.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Edit ed;
static int shift, tab_col = -1, was_array;
static const RGB ref_color[] = {{0, 80, 200}, {190, 30, 30}, {120, 40, 160}, {0, 120, 60}, {190, 100, 0}, {0, 120, 140}};
enum { NCOLOR = sizeof ref_color / sizeof *ref_color };

static int wordy(char c) { return isalnum((unsigned char)c) || c == '_' || c == '.' || (unsigned char)c >= 0x80; }
static int formula(void) { return ed.n && *ed.t == '='; }

/* a cell, a column or a row at p (kind 1 both, 2 a column, 3 a row): its bytes */
static int ref_at(const char *p, int *r, int *c, int *kind)
{
	const char *q = p;
	char b[24];
	int n = 0, letters = 0, digits = 0;
	for (; *q && n < 22 && (isalnum((unsigned char)*q) || *q == '$'); q++) {
		if (*q == '$')
			continue;
		if (isalpha((unsigned char)*q) ? digits : 0)
			return 0;
		letters += isalpha((unsigned char)*q) != 0, digits += isdigit((unsigned char)*q) != 0;
		b[n++] = *q;
	}
	b[n] = 0;
	if (!n || wordy(*q) || letters > 3)
		return 0;
	*kind = letters && digits ? 1 : letters ? 2 : 3;
	if (*kind == 2)
		b[n++] = '1', b[n] = 0;
	if (*kind == 3) {
		*r = atoi(b) - 1, *c = 0;
		return *r >= 0 && *r < ROWS ? (int)(q - p) : 0;
	}
	return cell_parse(b, r, c) == n ? (int)(q - p) : 0;
}

int edit_refs(Ref *out, int max)
{
	int n = 0;
	if (!formula())
		return 0;
	for (int i = 1; i < ed.n && n < max;) {
		const char *p = ed.t + i;
		if (*p == '"') {
			for (i++; i < ed.n && ed.t[i] != '"'; i++)
				;
			i++;
			continue;
		}
		if (!wordy(*p) && *p != '$' && *p != '\'') {
			i++;
			continue;
		}
		int from = i, slot = ed.slot, r, c, r1, c1, k, k1, l = 0;
		if (*p == '\'') {   /* ('A sheet'!A1) */
			char nm[256];
			for (l = 1; p[l] && l < 250 && !(p[l] == '\'' && p[l + 1] != '\''); l += p[l] == '\'' ? 2 : 1)
				;
			int z = 0;
			for (int j = 1; j < l && z < 250; j++)
				nm[z++] = p[j], j += p[j] == '\'';
			nm[z] = 0;
			if (p[l] != '\'' || p[l + 1] != '!' || (slot = book_find_tab(book, nm, (size_t)z)) < 0) {
				i += l + 1;
				continue;
			}
			l += 2;
		} else {
			while (wordy(p[l]))
				l++;
			if (p[l] == '!') {
				if ((slot = book_find_tab(book, p, (size_t)l)) < 0) {
					i += l + 1;
					continue;
				}
				l++;
			} else
				l = 0;
		}
		int m = ref_at(p + l, &r, &c, &k), m1 = 0;
		if (m && p[l + m] == ':')
			m1 = ref_at(p + l + m + 1, &r1, &c1, &k1);
		if (!m || p[l + m] == '(' || (k != 1 && (!m1 || k1 != k))) {
			i += l;
			while (i < ed.n && (wordy(ed.t[i]) || ed.t[i] == '$'))
				i++;
			i += i == from;
			continue;
		}
		if (m1 && k1 == k)
			m += m1 + 1;
		else
			r1 = r, c1 = c;
		if (k == 2) r = 0, r1 = ROWS - 1;
		if (k == 3) c = 0, c1 = COLS - 1;
		Rect q = {r < r1 ? r : r1, c < c1 ? c : c1, r > r1 ? r : r1, c > c1 ? c : c1};
		int same = -1;
		for (int j = 0; j < n; j++)
			if (out[j].slot == slot && !memcmp(&out[j].q, &q, sizeof q))
				same = j;
		static int next;
		next = n ? next : 0;
		out[n] = (Ref){from, from + l + m, slot, q, same >= 0 ? out[same].c : ref_color[next++ % NCOLOR]};
		n++, i = from + l + m;
	}
	return n;
}

/* ---------- its text ---------- */

/* how well a function's name goes with what's typed, for its place in the list: with the same accents first */
static int closer(const char *a, const char *b, const char *w, int n)
{
	char fa[64], fb[64], fw[64];
	i18n_fold(a, fa, sizeof fa), i18n_fold(b, fb, sizeof fb), snprintf(fw, sizeof fw, "%.*s", n > 60 ? 60 : n, w);
	char t[64];
	i18n_fold(fw, t, sizeof t);
	int x = strncmp(fa, t, strlen(t)) != 0, y = strncmp(fb, t, strlen(t)) != 0;
	return x != y ? x - y : i18n_collate(a, b);
}

static void complete(void)   /* (the functions that begin as the word before the caret) */
{
	char w[64], f[64];
	ed.ncomp = ed.comp = 0;
	int i = ed.caret;
	if (!formula() || ed.anch != ed.caret || (i < ed.n && wordy(ed.t[i])))
		return;
	int quoted = 0;
	for (int k = 0; k < i; k++)
		quoted ^= ed.t[k] == '"';
	while (i > 1 && wordy(ed.t[i - 1]))
		i--;
	if (quoted || i == ed.caret || ed.caret - i > 40 || isdigit((unsigned char)ed.t[i]) || (i > 1 && strchr("!'$", ed.t[i - 1])))
		return;
	ed.word = i;
	int n = fn_folded(ed.t + i, (size_t)(ed.caret - i), w, sizeof w);
	for (int k = 0; k < nfunctions; k++) {
		const char *nm = fn_name(k, D_LOCAL);
		fn_folded(nm, strlen(nm), f, sizeof f);
		if (!strncmp(f, w, (size_t)n)) {
			int at = ed.ncomp < 40 ? ed.ncomp++ : 39;
			for (; at > 0 && closer(fn_name(ed.fn[at - 1], D_LOCAL), nm, ed.t + i, ed.caret - i) > 0; at--)
				ed.fn[at] = ed.fn[at - 1];
			ed.fn[at] = k;
		}
	}
	ed.ncomp = ed.ncomp > 8 ? 8 : ed.ncomp;
	if (ed.ncomp == 1 && strlen(fn_name(ed.fn[0], D_LOCAL)) == (size_t)(ed.caret - i) && ed.t[ed.caret] == '(')
		ed.ncomp = 0;
}

static void changed(void)
{
	complete();
	ui_caret_restart();
	ui_damage(grid), ui_damage(fbar);
}

static void splice(int from, int to, const char *s, int n)
{
	if (ed.n - (to - from) + n + 1 > ed.cap && !(ed.t = realloc(ed.t, (size_t)(ed.cap = (ed.n + n + 64) * 2))))
		abort();
	memmove(ed.t + from + n, ed.t + to, (size_t)(ed.n - to));
	memcpy(ed.t + from, s, (size_t)n);
	ed.n += n - (to - from), ed.t[ed.n] = 0;
	ed.caret = ed.anch = from + n;
}

void edit_insert_text(const char *s, int n)
{
	int a = ed.caret < ed.anch ? ed.caret : ed.anch, z = ed.caret < ed.anch ? ed.anch : ed.caret;
	splice(a, z, s, n);
	ed.from = -1;
	changed();
}

static void begin(int mode, int bar, const char *t, int n)
{
	const Tab *c = cur();
	ants_off();
	ed.mode = mode, ed.bar = bar, ed.slot = book->active, ed.r = c->r, ed.c = c->c, ed.n = ed.caret = ed.anch = 0, ed.from = -1, ed.ncomp = 0, ed.wrong = 0, shift = 0;
	Cell k = book_get(book, gcol(c->c), c->r);
	was_array = k.f && book->f[k.f - 1].array;
	splice(0, 0, t, n);
	in_sight(c->r, c->c);
	complete();
	refresh();
}

void edit_begin_typing(const char *s, int n) { begin(ED_ENTER, 0, s, n); }

void edit_open(int in_bar)
{
	const Tab *c = cur();
	if (ed.mode) {
		ed.bar = in_bar, ed.mode = ED_EDIT;
		refresh();
		return;
	}
	char *t = cell_source(book->active, c->r, c->c);
	begin(ED_EDIT, in_bar, t, (int)strlen(t));
	ed.ncomp = 0;
	free(t);
}

void edit_cancel(void)
{
	if (!ed.mode)
		return;
	ed.mode = ED_NONE;
	if (book->active != ed.slot)
		sheet_go(ed.slot);
	refresh();
}

char *cell_source(int slot, int r, int c)
{
	Cell k = book_get(book, GC(slot, c), r);
	const char *fm = book->fmt[book->style[k.st].fmt];
	char b[400], f[80];
	Val v;
	if (k.f) {
		char *t = formula_text(book, k.f - 1, r, GC(slot, c), D_LOCAL), *o = malloc(strlen(t) + 2);
		*o = '=', strcpy(o + 1, t);
		free(t);
		return o;
	}
	if (k.v.t == T_STR) {
		const char *t = book->str[k.v.s];
		int mark = *t == '=' || *t == '\'' || parse_typed(book, t, &v, f, sizeof f);   /* (a text that would be read as something else) */
		char *o = malloc(book->slen[k.v.s] + 2u);
		*o = '\'', strcpy(o + mark, t);
		return o;
	}
	if (k.v.t == T_NUM) {
		int d = fmt_is_date(fm);
		double x = k.v.d;
		if (d & 1 && x >= 0) {
			snprintf(f, sizeof f, "%s%s", loc_date(), x != (double)(int64_t)x ? " hh:mm:ss" : "");
			fmt_value(book, k.v, f, b, sizeof b, NULL);
		} else if (d == 2 && x >= 0)
			fmt_value(book, k.v, x >= 1 ? "[h]:mm:ss" : "hh:mm:ss", b, sizeof b, NULL);
		else {
			int pct = strchr(fm, '%') != NULL;
			snprintf(b, sizeof b, "%.15g%s", pct ? x * 100 : x, pct ? "%" : "");
			for (char *p = b; *p; p++)
				*p = *p == '.' ? loc_dec() : *p == 'e' ? 'E' : *p;
		}
	} else
		fmt_value(book, k.v, "", b, sizeof b, NULL);
	return strdup(b);
}

/* ---------- put in the cell ---------- */

/* how a new formula's shown: as what it reads, when that's money, a date or a percentage and it goes on being one */
static uint16_t format_read(const Formula *f, int r, int c)
{
	uint16_t got = 0;
	int times = 0, over = 0;
	for (int i = 0; i < f->n; i++) {
		const Op *o = &f->code[i];
		times |= o->op == O_MUL, over |= o->op == O_DIV;
		if (o->op == O_CALL ? o->n != 1 || o->fl == NOFN || functions[o->fl].id > F_MAX : o->op > O_DIV && o->op != O_POS && o->op != O_NEG)
			return 0;
		if ((o->op != O_REF && o->op != O_RANGE) || o->fl & (DEAD | ALL_R | ALL_C))
			continue;
		int rr = o->fl & ABS_R ? o->a : r + o->a, cc = o->fl & ABS_C ? o->b : c + o->b, slot = o->n ? o->n - 1 : ed.slot;
		if (rr < 0 || cc < 0 || rr >= ROWS || cc >= COLS || !book->tab[slot])
			return 0;
		uint16_t is = book->style[book_get(book, GC(slot, cc), rr).st].fmt;
		const char *n = book->fmt[is], *g = book->fmt[got];
		if (!*n || is == got || !strcmp(n, "@"))
			over |= is == got && *n && over ? 2 : 0;
		else if (!*g || strchr(g, '%'))   /* (a price and a percentage: a price) */
			got = is;
		else if (!strchr(n, '%'))
			return 0;
	}
	const char *g = book->fmt[got];
	return (times || over) && (fmt_is_date(g) || (strchr(g, '%') && !times)) ? 0 : over > 1 ? 0 : got;
}

static int put_in(int r, int c, int array)
{
	int gc = GC(ed.slot, c);
	Cell was = book_get(book, gc, r), k = {{0}, 0, was.st};
	char fm[80] = "";
	if (formula() && ed.n > 1) {
		int64_t f = formula_compile(book, ed.t + 1, r, gc, D_LOCAL | (array ? D_ARRAY : 0));
		int at = formula_error_at() + 1;
		for (int i = 0; f < 0 && i < 6; i++) {   /* (brackets left open: shut) */
			char *t = malloc((size_t)ed.n + 8);
			memcpy(t, ed.t, (size_t)ed.n), memset(t + ed.n, ')', (size_t)i + 1), t[ed.n + i + 1] = 0;
			f = formula_compile(book, t + 1, r, gc, D_LOCAL | (array ? D_ARRAY : 0));
			free(t);
		}
		if (f < 0) {
			ed.caret = ed.anch = at > ed.n ? ed.n : at, ed.ncomp = 0;
			while (ed.caret > 0 && ((unsigned char)ed.t[ed.caret] & 0xc0) == 0x80)
				ed.anch = --ed.caret;
			ed.wrong = 1, ed.from = -1;   /* (said under it, until the next key) */
			return 0;
		}
		k.f = (uint32_t)f + 1;
	} else if (ed.n && *ed.t == '\'')
		k.v = val_str(book, ed.t + 1, (size_t)ed.n - 1);
	else if (ed.n && !strcmp(book->fmt[book->style[was.st].fmt], "@"))   /* (a cell for text: as it's typed) */
		k.v = val_str(book, ed.t, (size_t)ed.n);
	else if (ed.n && !parse_typed(book, ed.t, &k.v, fm, sizeof fm))
		k.v = val_str(book, ed.t, (size_t)ed.n);
	Style s = book->style[was.st];
	const char *have = book->fmt[s.fmt];
	if (k.v.t == T_NUM && !*fm && strchr(have, '%') && !strchr(ed.t, '%'))   /* (5 in a cell for percentages: 5%) */
		k.v = val_num(k.v.d / 100);
	if (*fm && (!*have || (fmt_is_date(have) == 0) != (fmt_is_date(fm) == 0)))
		s.fmt = book_fmt(book, fm);
	else if (!*fm && k.f && !*have)
		s.fmt = format_read(&book->f[k.f - 1], r, c);
	if (ed.n && memchr(ed.t, '\n', (size_t)ed.n))
		s.flags |= S_WRAP;
	k.st = memcmp(&s, &book->style[was.st], sizeof s) ? book_style(book, &s) : was.st;
	edit_cell(book, gc, r, (Cell){k.v, k.f, 0});
	edit_style(book, gc, r, k.st);
	return 1;
}

int edit_type(int slot, int r, int c, const char *text)   /* (as if it were typed there; between edit_begin and edit_end) */
{
	Edit was = ed;
	ed = (Edit){.slot = slot, .r = r, .c = c, .t = (char *)text, .n = (int)strlen(text)};
	int ok = put_in(r, c, 0);
	ed = was;
	return ok;
}

static int commit(int all, int array)
{
	if (!ed.mode)
		return 1;
	char *was = cell_source(ed.slot, ed.r, ed.c);
	int same = !strcmp(was, ed.t) && !all && !array;
	free(was);
	Rect q = {ed.r, ed.c, ed.r, ed.c};
	if (all && book->active == ed.slot)
		q = chosen();
	if (!same) {
		edit_begin(book, _("Typing"));
		int ok = 1;
		for (int r = q.r0; r <= q.r1 && ok && r - q.r0 < 100000; r++)
			for (int c = q.c0; c <= q.c1 && ok; c++)
				ok = put_in(r, c, array || was_array);
		if (ok && q.c0 == q.c1 && book->active == ed.slot && !col_own(cur(), q.c0)) {   /* (a number too wide for a column nobody's sized: it widens) */
			book_recalc(book);
			int w = book_val(book, gcol(q.c0), q.r0).t == T_NUM ? fit_cell(q.r0, q.c0) : 0;
			if (w * zoom / 100 > col_width(q.c0) && *book->fmt[style_at(q.r0, q.c0)->fmt])
				edit_width(book, book->active, q.c0, w);
		}
		edit_end(book);
		if (!ok) {
			refresh();
			return 0;
		}
	}
	ed.mode = ED_NONE;
	if (book->active != ed.slot)
		sheet_go(ed.slot);
	refresh();
	return 1;
}

int edit_commit(void)
{
	tab_col = -1;
	return commit(0, 0);
}

/* ---------- pointing at cells ---------- */

int edit_points(void)
{
	if (!formula() || ed.caret != ed.anch)
		return 0;
	if (ed.from >= 0 && ed.caret == ed.to)
		return 1;
	int i = ed.caret;
	while (i > 0 && ed.t[i - 1] == ' ')
		i--;
	int quoted = 0;
	for (int k = 0; k < i; k++)
		quoted ^= ed.t[k] == '"';
	return i > 0 && !quoted && strchr("=(;,+-*/^&<>:", ed.t[i - 1]) && (ed.caret == ed.n || !wordy(ed.t[ed.caret]));
}

void edit_point(int r, int c, int extend)
{
	char t[400], a[16], b[16];
	int n = 0;
	if (ed.from < 0 || ed.caret != ed.to) {
		if (!edit_points())
			return;
		ed.from = ed.to = ed.caret, extend = 0;
	}
	if (!extend)
		ed.pr = r, ed.pc = c;
	ed.qr = r, ed.qc = c;
	if (book->active != ed.slot) {
		const char *nm = book->tab[book->active]->name;
		int plain = !isdigit((unsigned char)*nm), x, y;
		for (const char *p = nm; *p; p++)
			plain &= isalnum((unsigned char)*p) || *p == '_' || (unsigned char)*p >= 0x80;
		plain = plain && !cell_parse(nm, &x, &y);
		if (!plain)
			t[n++] = '\'';
		for (const char *p = nm; *p && n < 300; p++) {
			if (*p == '\'')
				t[n++] = '\'';
			t[n++] = *p;
		}
		if (!plain)
			t[n++] = '\'';
		t[n++] = '!';
	}
	int r0 = ed.pr < r ? ed.pr : r, r1 = ed.pr < r ? r : ed.pr, c0 = ed.pc < c ? ed.pc : c, c1 = ed.pc < c ? c : ed.pc;
	if (r0 < 0 || c0 < 0) {   /* (all of a column, or of a row) */
		cell_name(a, sizeof a, 0, c0 < 0 ? 0 : c0), cell_name(b, sizeof b, 0, c1 < 0 ? 0 : c1);
		a[strlen(a) - 1] = 0, b[strlen(b) - 1] = 0;
		n += r0 < 0 ? snprintf(t + n, sizeof t - (size_t)n, "%s:%s", a, b) : snprintf(t + n, sizeof t - (size_t)n, "%d:%d", r0 + 1, r1 + 1);
	} else {
		Rect m = merged(r0, c0);
		int one = (r0 == r1 && c0 == c1) || (m.r1 >= r1 && m.c1 >= c1);
		cell_name(a, sizeof a, r0, c0), cell_name(b, sizeof b, r1, c1);
		n += one ? snprintf(t + n, sizeof t - (size_t)n, "%s", a) : snprintf(t + n, sizeof t - (size_t)n, "%s:%s", a, b);
	}
	int from = ed.from;
	splice(from, ed.to, t, n);
	ed.from = from, ed.to = from + n, ed.ncomp = 0;
	if (r >= 0 && c >= 0)
		in_sight(r, c);
	ui_caret_restart();
	ui_damage(grid), ui_damage(fbar);
}

static void turn_dollars(void)   /* (F4: A1, $A$1, A$1, $A1) */
{
	Ref ref[32];
	int n = edit_refs(ref, 32);
	for (int i = 0; i < n; i++) {
		if (ed.caret < ref[i].from || ed.caret > ref[i].to)
			continue;
		char o[64];
		int k = 0, from = ref[i].from, end = ref[i].to;
		for (int j = from; j < end; j++)
			if (ed.t[j] == '!')
				from = j + 1;
		const char *p = ed.t + from;
		int dc = *p == '$', dr = 0;
		for (int j = 1; from + j < end && p[j] != ':'; j++)
			dr |= p[j] == '$';
		int next = (dc && dr) ? 1 : !dc && dr ? 2 : dc ? 0 : 3;   /* (1: the row's alone, 2: the column's, 3 both) */
		if (end - from > 40)
			return;
		for (int j = from; j < end; j++) {
			char c = ed.t[j], b = j > from ? ed.t[j - 1] : ':';
			if (c == '$')
				continue;
			if (b == '$')
				b = j - 1 > from ? ed.t[j - 2] : ':';
			if (isalpha((unsigned char)c) && !isalpha((unsigned char)b) && next & 2) o[k++] = '$';
			if (isdigit((unsigned char)c) && !isdigit((unsigned char)b) && next & 1) o[k++] = '$';
			o[k++] = c;
		}
		int pointed = ed.from >= 0;
		splice(from, end, o, k);
		ed.from = pointed ? -1 : ed.from;
		changed();
		return;
	}
}

/* ---------- keys ---------- */

static int back_one(int i)
{
	while (i > 0 && ((unsigned char)ed.t[--i] & 0xc0) == 0x80)
		;
	return i;
}
static int on_one(int i)
{
	while (i < ed.n && ((unsigned char)ed.t[++i] & 0xc0) == 0x80)
		;
	return i;
}

static void take_completion(void)
{
	const char *nm = fn_name(ed.fn[ed.comp], D_LOCAL);
	char t[64];
	int n = snprintf(t, sizeof t, "%s(", nm), word = ed.word, open = ed.t[ed.caret] == '(';
	splice(word, ed.caret + open, t, n);
	ed.from = -1, ed.ncomp = 0;
	ui_caret_restart();
	ui_damage(grid), ui_damage(fbar);
}

static void onward(int dr, int dc)
{
	int r, c;
	step(dr, dc, 0, 0, &r, &c);
	choose(r, c, 0);
}

int edit_key(KeySym k, const char *s, int n, unsigned st)
{
	int ctrl = (st & ControlMask) != 0, sh = (st & ShiftMask) != 0, alt = (st & Mod1Mask) != 0;
	k = n > 0 ? k : k == XK_KP_Home ? XK_Home : k == XK_KP_End ? XK_End : k == XK_KP_Prior ? XK_Prior : k == XK_KP_Next ? XK_Next : k;
	if (ed.wrong && k != XK_Shift_L && k != XK_Shift_R && k != XK_Control_L && k != XK_Control_R)
		ed.wrong = 0, ui_damage(grid);
	if (ed.ncomp && !ctrl && !alt) {
		if (k == XK_Up || k == XK_Down) {
			ed.comp = (ed.comp + (k == XK_Up ? ed.ncomp - 1 : 1)) % ed.ncomp;
			ui_damage(grid);
			return 1;
		}
		if (k == XK_Tab) {
			take_completion();
			return 1;
		}
		if (k == XK_Escape) {
			ed.ncomp = 0;
			ui_damage(grid);
			return 1;
		}
	}
	switch (k) {
	case XK_Escape: edit_cancel(); return 1;
	case XK_Return: case XK_KP_Enter:
		if (alt || (ctrl && ed.mode == ED_EDIT && ed.bar && !sh)) {
			edit_insert_text("\n", 1);
			return 1;
		}
		if (ctrl) {
			commit(!sh, sh);   /* (Ctrl: in all that's chosen; with Shift too: worked out for each of its ranges' cells) */
			return 1;
		}
		{
			int col = tab_col;
			if (commit(0, 0)) {
				if (col >= 0 && !sh)
					cur()->c = col;
				tab_col = -1;
				onward(sh ? -1 : 1, 0);
			}
		}
		return 1;
	case XK_Tab: case XK_ISO_Left_Tab: {
		int col = tab_col >= 0 ? tab_col : ed.c;
		sh |= k == XK_ISO_Left_Tab;
		if (commit(0, 0))
			onward(0, sh ? -1 : 1), tab_col = col;
		return 1;
	}
	case XK_F2: ed.mode = ed.mode == ED_ENTER ? ED_EDIT : ED_ENTER; refresh(); return 1;
	case XK_F4: turn_dollars(); return 1;
	case XK_BackSpace: case XK_Delete: case XK_KP_Delete: {
		int a = ed.caret, z = ed.anch;
		if (k == XK_KP_Delete && n > 0)
			break;
		if (a == z) {
			if (k == XK_BackSpace)
				a = back_one(a);
			else
				z = on_one(z);
			if (ctrl && k == XK_BackSpace)
				while (a > 0 && wordy(ed.t[a - 1]) && wordy(ed.t[a]))
					a = back_one(a);
		}
		splice(a < z ? a : z, a < z ? z : a, "", 0);
		ed.from = -1;
		changed();
		return 1;
	}
	case XK_Left: case XK_Right: case XK_Up: case XK_Down: case XK_Home: case XK_End: case XK_Prior: case XK_Next:
	case XK_KP_Left: case XK_KP_Right: case XK_KP_Up: case XK_KP_Down: {
		int dr = k == XK_Up || k == XK_KP_Up ? -1 : k == XK_Down || k == XK_KP_Down ? 1 : 0, dc = k == XK_Left || k == XK_KP_Left ? -1 : k == XK_Right || k == XK_KP_Right ? 1 : 0;
		if (n > 0 && k >= XK_KP_Space && k <= XK_KP_9)
			break;
		if (ed.mode == ED_ENTER) {
			if (!dr && !dc)
				return 1;
			if (edit_points()) {   /* (the cell one on from where it's pointing, or from its own) */
				int on = ed.from >= 0 && ed.caret == ed.to, r = on ? ed.qr : book->active == ed.slot ? ed.r : cur()->r, c = on ? ed.qc : book->active == ed.slot ? ed.c : cur()->c;
				r += dr, c += dc;
				if (r >= 0 && c >= 0 && r < ROWS && c < COLS)
					edit_point(r, c, sh);
				return 1;
			}
			if (commit(0, 0))
				onward(dr, dc), tab_col = -1;
			return 1;
		}
		int to = ed.caret;
		if (dc)
			to = dc < 0 ? back_one(to) : on_one(to);
		if (dc && ctrl)
			while (to > 0 && to < ed.n && wordy(ed.t[to - 1]) == wordy(ed.t[to]) && wordy(ed.t[to]))
				to = dc < 0 ? back_one(to) : on_one(to);
		if (k == XK_Home) {
			while (to > 0 && (ctrl || ed.t[to - 1] != '\n'))
				to--;
		} else if (k == XK_End)
			while (to < ed.n && (ctrl || ed.t[to] != '\n'))
				to++;
		if (dr) {   /* (a line up or down, as far along) */
			int a = to, col;
			while (a > 0 && ed.t[a - 1] != '\n')
				a--;
			col = to - a;
			if (dr < 0 && a > 0) {
				int b = a - 1;
				while (b > 0 && ed.t[b - 1] != '\n')
					b--;
				to = b + col < a - 1 ? b + col : a - 1;
			} else if (dr > 0) {
				int b = to;
				while (b < ed.n && ed.t[b] != '\n')
					b++;
				if (b < ed.n) {
					int e = b + 1;
					while (e < ed.n && ed.t[e] != '\n')
						e++;
					to = b + 1 + col < e ? b + 1 + col : e;
				}
			}
			while (to > 0 && to < ed.n && ((unsigned char)ed.t[to] & 0xc0) == 0x80)
				to--;
		}
		ed.caret = to, ed.anch = sh ? ed.anch : to, ed.ncomp = 0, ed.from = -1;
		ui_caret_restart();
		ui_damage(grid), ui_damage(fbar);
		return 1;
	}
	default: break;
	}
	if (ctrl && !alt && (k == XK_a || k == XK_A)) {
		ed.anch = 0, ed.caret = ed.n, ed.ncomp = 0;
		ui_damage(grid), ui_damage(fbar);
		return 1;
	}
	if (ctrl || alt || n <= 0 || (unsigned char)*s < 32 || *s == 127)
		return 0;
	char dec = loc_dec();
	int pad = k == XK_KP_Decimal || k == XK_KP_Separator;   /* (the keypad's: the user's own decimal mark) */
	edit_insert_text(pad ? &dec : s, pad ? 1 : n);
	return 1;
}

/* ---------- drawn ---------- */

static int line_of(int at, int *from, int *to)
{
	int i = 0, a = 0;
	for (int k = 0; k < at; k++)
		if (ed.t[k] == '\n')
			i++, a = k + 1;
	*from = a, *to = at;
	while (*to < ed.n && ed.t[*to] != '\n')
		++*to;
	return i;
}

/* typed in the formula bar: the caret's the grid's, which has the keyboard, but it's there (for its draw to say so) */
static int bar_caret[4];
void edit_caret_in_bar(void) { ui_caret_is(grid, bar_caret[0], bar_caret[1], bar_caret[2], bar_caret[3]); }

void edit_draw_text(Surface *s, BFont *f, int x, int y, int w, int h, int with_caret, int hold)
{
	Ref ref[32];
	int nref = edit_refs(ref, 32), a = ed.caret < ed.anch ? ed.caret : ed.anch, z = ed.caret < ed.anch ? ed.anch : ed.caret, from, to, cl = line_of(ed.caret, &from, &to), fh = font_height(f);
	int cx = font_width(f, ed.t + from, ed.caret - from), sh = 0;
	if (hold && cx > w - 4)
		sh = cx - w + 4;
	if (with_caret)
		shift = sh;
	draw_clip(s, x - 2, y - 1, w + 4, h + 2);
	int line = 0;
	for (int i = 0; i <= ed.n;) {
		int e = i;
		while (e < ed.n && ed.t[e] != '\n')
			e++;
		int px = x - sh, base = y + line * fh + font_ascent(f);
		for (int k = i; k < e;) {   /* (a piece at a time: to where a colour or what's chosen begins or ends) */
			int stop = e;
			RGB c = C_TEXT;
			for (int j = 0; j < nref; j++) {
				if (k >= ref[j].from && k < ref[j].to)
					c = ref[j].c, stop = ref[j].to < stop ? ref[j].to : stop;
				else if (ref[j].from > k && ref[j].from < stop)
					stop = ref[j].from;
			}
			int lit = k >= a && k < z;
			stop = lit && z < stop ? z : !lit && a > k && a < stop ? a : stop;
			int pw = font_width(f, ed.t + k, stop - k);
			if (lit)
				fill(s->pm, px, y + line * fh, pw, fh, C_SELECT);
			font_draw(f, s, px, base, lit ? C_SELTEXT : c, ed.t + k, stop - k);
			px += pw, k = stop;
		}
		i = e + 1, line++;
	}
	if (with_caret) {
		ui_caret_is(grid, x - sh + cx, y + cl * fh, 1, fh);
		if (ed.bar)
			memcpy(bar_caret, grid->caret_box, sizeof bar_caret);
		if (ui_caret_shown(grid))
			fill(s->pm, x - sh + cx, y + cl * fh, 1, fh, C_TEXT);
	}
	draw_unclip(s);
}

int edit_index_at(BFont *f, int x, int y)
{
	int i = 0;
	for (int l = y / font_height(f); l > 0 && i < ed.n; i++)
		l -= ed.t[i] == '\n';
	int from = i, was = 0;
	x += shift;
	while (i < ed.n && ed.t[i] != '\n') {
		int next = on_one(i), w = font_width(f, ed.t + from, next - from);
		if (x < (was + w) / 2)
			break;
		was = w, i = next;
	}
	return i;
}

static struct { int x, y, w; } pop;
void edit_draw_pop(Surface *s, int x, int y)
{
	static const char *const group[] = {N_("Mathematics"), N_("Statistics"), N_("Logic"), N_("Text"), N_("Dates and times"), N_("Lookup"), N_("Finance"), N_("Information")};
	pop.w = 0;
	if (ed.wrong) {
		const char *t = _("The formula has something that isn't right where the caret now is.");
		int w = font_width(ui_font(0), t, -1) + 10;
		x = x + w > grid->x + grid->w - 18 ? grid->x + grid->w - 18 - w : x;
		y = y + 19 > grid->y + grid->h - 24 ? y - 48 : y;
		fill(s->pm, x, y, w, 19, C_TEXT), fill(s->pm, x + 1, y + 1, w - 2, 17, (RGB){255, 255, 225});
		font_draw(ui_font(0), s, x + 5, y + 13, C_TEXT, t, -1);
		return;
	}
	if (!ed.ncomp) {
		if (formula() && ed.caret == ed.anch)
			fn_hint_draw(s, x, y);
		return;
	}
	int nw = 0, gw = 0;
	const char *about = fn_about(ed.fn[ed.comp]);
	for (int i = 0; i < ed.ncomp; i++) {
		int a = font_width(ui_font(1), fn_name(ed.fn[i], D_LOCAL), -1), b = font_width(ui_font(0), _(group[functions[ed.fn[i]].group]), -1);
		nw = a > nw ? a : nw, gw = b > gw ? b : gw;
	}
	gw += nw + 28, pop.w = font_width(ui_font(0), about, -1) + 14;   /* (under them, what the one lit does) */
	pop.w = pop.w > gw ? pop.w : gw;
	int h = ed.ncomp * 18 + 4, foot = 19;
	h += foot;
	x = x + pop.w > grid->x + grid->w - 18 ? grid->x + grid->w - 18 - pop.w : x;
	if (y + h > grid->y + grid->h - 24)
		y -= h + 26;
	pop.x = x, pop.y = y;
	Pixmap d = s->pm;
	fill(d, x, y, pop.w, h, C_TEXT), fill(d, x + 1, y + 1, pop.w - 2, h - 2, C_WINDOW);
	for (int i = 0; i < ed.ncomp; i++) {
		int on = i == ed.comp;
		if (on)
			fill(d, x + 2, y + 2 + i * 18, pop.w - 4, 18, C_SELECT);
		font_draw(ui_font(1), s, x + 6, y + 14 + i * 18, on ? C_SELTEXT : C_TEXT, fn_name(ed.fn[i], D_LOCAL), -1);
		font_draw(ui_font(0), s, x + nw + 20, y + 14 + i * 18, on ? C_SELTEXT : C_GRAYTEXT, _(group[functions[ed.fn[i]].group]), -1);
	}
	fill(d, x + 1, y + h - foot - 1, pop.w - 2, 1, C_SHADOW), fill(d, x + 1, y + h - foot, pop.w - 2, foot - 1, (RGB){255, 255, 225});
	font_draw(ui_font(0), s, x + 6, y + h - 6, C_TEXT, about, -1);
}

int edit_pop_event(XEvent *e)
{
	if (!ed.mode || !ed.ncomp || !pop.w || e->type != ButtonPress || e->xbutton.button != Button1 || e->xbutton.window != win->xwin)
		return 0;
	int x = e->xbutton.x - pop.x, i = (e->xbutton.y - pop.y - 2) / 18;
	if (x < 0 || x >= pop.w || e->xbutton.y < pop.y + 2 || i >= ed.ncomp)
		return 0;
	ed.comp = i;
	take_completion();
	return 1;
}

/* ---------- the formula bar ---------- */

enum { NO_X = 110, YES_X = 128, FX_X = 150, BOX_X = 176 };

void fbar_draw(Widget *w, Surface *s)
{
	Pixmap d = s->pm;
	int y = w->y, on = ed.mode != 0, bw = w->x + w->w - BOX_X - 4;
	fill(d, w->x, y, w->w, w->h, C_FACE);
	fill(d, 104, y + 4, 1, 19, C_SHADOW), fill(d, 105, y + 4, 1, 19, C_HILIGHT);
	RGB no = on ? (RGB){190, 0, 0} : C_GRAYTEXT, yes = on ? (RGB){0, 130, 0} : C_GRAYTEXT;
	for (int i = 0; i < 9; i++)
		fill(d, NO_X + 3 + i, y + 9 + i, 2, 1, no), fill(d, NO_X + 11 - i, y + 9 + i, 2, 1, no);
	for (int i = 0; i < 4; i++)
		fill(d, YES_X + 4 + i, y + 13 + i, 2, 2, yes);
	for (int i = 0; i < 7; i++)
		fill(d, YES_X + 7 + i, y + 16 - i, 2, 2, yes);
	font_draw(works_font("Liberation Serif", 15, 0, 1), s, FX_X + 4, y + 18, C_TEXT, "fx", -1);
	fill(d, BOX_X, y + 3, bw, 21, C_WINDOW), bevel(d, BOX_X, y + 3, bw, 21, BEVEL_SUNKEN);
	BFont *f = ui_font(0);
	int ty = y + 3 + (21 - font_height(f)) / 2;
	if (on) {
		int from, to, l = line_of(ed.caret, &from, &to);
		draw_clip(s, BOX_X + 2, y + 5, bw - 4, 17);
		edit_draw_text(s, f, BOX_X + 5, ty - l * font_height(f), bw - 10, (l + 1) * font_height(f), ed.bar, font_width(f, ed.t, ed.n) > bw - 14);
		draw_unclip(s);
		return;
	}
	const Tab *t = cur();
	char *src = cell_source(book->active, t->r, t->c);
	for (char *p = src; *p; p++)
		*p = *p == '\n' ? ' ' : *p;
	Cell k = book_get(book, gcol(t->c), t->r);
	draw_clip(s, BOX_X + 2, y + 5, bw - 4, 17);
	int x = BOX_X + 5;
	if (k.f && book->f[k.f - 1].array)
		font_draw(f, s, x, ty + font_ascent(f), C_TEXT, "{", 1), x += font_width(f, "{", 1);
	font_draw(f, s, x, ty + font_ascent(f), C_TEXT, src, -1);
	if (x > BOX_X + 5)
		font_draw(f, s, x + font_width(f, src, -1), ty + font_ascent(f), C_TEXT, "}", 1);
	draw_unclip(s);
	free(src);
}

int fbar_event(Widget *w, XEvent *e)
{
	static int dragging;
	int x = e->type == MotionNotify ? e->xmotion.x : e->xbutton.x;
	(void)w;
	win->focus = grid;
	if (e->type == ButtonPress && e->xbutton.button == Button1) {
		if (x >= NO_X && x < YES_X)
			edit_cancel();
		else if (x >= YES_X && x < FX_X)
			edit_commit();
		else if (x >= FX_X && x < BOX_X) {
			if (!ed.mode)
				edit_begin_typing("=", 1);
		} else if (x >= BOX_X) {
			edit_open(1);
			shift = 0;
			ed.caret = ed.anch = edit_index_at(ui_font(0), x - BOX_X - 5, 0), dragging = 1, ed.from = -1;
			refresh();
		}
	} else if (e->type == MotionNotify && dragging && ed.mode) {
		ed.caret = edit_index_at(ui_font(0), x - BOX_X - 5, 0);
		ui_damage(grid), ui_damage(fbar);
	} else if (e->type == ButtonRelease)
		dragging = 0;
	return 1;
}
