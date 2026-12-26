/* deskpad-cmd: the terminal's state and the escape sequences that change it (see term.h). */
#define _XOPEN_SOURCE 700
#include "term.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { S_GROUND, S_ESC, S_CSI, S_OSC, S_OSC_ESC, S_STRING, S_STRING_ESC, S_CHARSET, S_SKIP1 };
enum { M_ORIGIN = 1, M_WRAP = 2, M_INSERT = 4, M_APP_CURSOR = 8, M_APP_KEYPAD = 16, M_HIDE = 32, M_BRACKET = 64,
       M_SGR = 128, M_NEWLINE = 256 };

typedef struct { int x, y; uint32_t fg, bg; uint8_t attr; int g[2], gl, origin; } Saved;

struct Term {
	int cols, rows, hist_max;
	Cell **line, **other;        /* the screen in use, and the one that isn't (the alternate, or the main) */
	int alt;
	Cell **hist;                 /* a ring: what scrolled off the main screen's top */
	int *hist_len, hist_n, hist_at;
	long first;                  /* (the oldest kept line's number) */
	int x, y, wrap_next, top, bot;
	uint32_t fg, bg;
	uint8_t attr;
	unsigned mode;
	int mouse;
	int g[2], gl, charset_slot;  /* G0 and G1 ('0': line drawing), which is in use */
	Saved saved[2];
	unsigned char *tab;
	int state, par[16], npar, par_seen;
	unsigned sub;                /* (which of them came after a colon: a part of the one before, as 4:3 is) */
	char lead, inter;
	char osc[512];
	int osc_n;
	uint32_t u;                  /* a UTF-8 character being put together, and how many bytes it still wants */
	int u_left;
	uint32_t last;               /* (the last character written: REP's) */
	char title[256];
	int title_new, bell;
	void (*out)(const char *s, size_t n);
};

static Cell blank(const Term *t)
{
	return (Cell){0, COL_DEFAULT, t->bg, 0};   /* (erased cells take the background in use) */
}

static Cell *new_line(const Term *t, int cols)
{
	Cell *l = malloc((size_t)cols * sizeof *l);
	for (int i = 0; l && i < cols; i++)
		l[i] = (Cell){0, COL_DEFAULT, COL_DEFAULT, 0};
	(void)t;
	return l;
}

static void clear_cells(Term *t, int y, int x0, int x1)
{
	Cell b = blank(t);
	for (int x = x0 < 0 ? 0 : x0; x < x1 && x < t->cols; x++)
		t->line[y][x] = b;
}

/* a line scrolled off the main screen's top: kept, without the empty cells at its end */
static void remember(Term *t, const Cell *l)
{
	if (t->hist_max <= 0) {   /* (none kept: the lines' numbers go on all the same) */
		t->first++;
		return;
	}
	int n = t->cols;
	while (n > 0 && !l[n - 1].c && l[n - 1].bg == COL_DEFAULT)
		n--;
	Cell *copy = malloc((size_t)(n ? n : 1) * sizeof *copy);
	if (!copy)
		return;
	memcpy(copy, l, (size_t)n * sizeof *copy);
	int at = (t->hist_at + t->hist_n) % t->hist_max;
	if (t->hist_n == t->hist_max) {   /* (full: the oldest goes) */
		free(t->hist[t->hist_at]);
		at = t->hist_at;
		t->hist_at = (t->hist_at + 1) % t->hist_max;
		t->first++;
	} else
		t->hist_n++;
	t->hist[at] = copy;
	t->hist_len[at] = n;
}

static void scroll_up(Term *t, int top, int bot, int n)
{
	if (n > bot - top + 1)
		n = bot - top + 1;
	for (int k = 0; k < n; k++) {
		Cell *l = t->line[top];
		if (!t->alt && top == 0)
			remember(t, l);
		memmove(&t->line[top], &t->line[top + 1], (size_t)(bot - top) * sizeof *t->line);
		t->line[bot] = l;
		clear_cells(t, bot, 0, t->cols);
	}
}

static void scroll_down(Term *t, int top, int bot, int n)
{
	if (n > bot - top + 1)
		n = bot - top + 1;
	for (int k = 0; k < n; k++) {
		Cell *l = t->line[bot];
		memmove(&t->line[top + 1], &t->line[top], (size_t)(bot - top) * sizeof *t->line);
		t->line[top] = l;
		clear_cells(t, top, 0, t->cols);
	}
}

static void set_tabs(Term *t, int from)
{
	for (int x = from; x < t->cols; x++)
		t->tab[x] = x % 8 == 0;
}

Term *term_new(int cols, int rows, int history, void (*out)(const char *s, size_t n))
{
	Term *t = calloc(1, sizeof *t);
	if (!t)
		return NULL;
	t->cols = cols, t->rows = rows, t->hist_max = history, t->out = out;
	t->line = calloc((size_t)rows, sizeof *t->line);
	t->other = calloc((size_t)rows, sizeof *t->other);
	t->hist = calloc((size_t)(history > 0 ? history : 1), sizeof *t->hist);
	t->hist_len = calloc((size_t)(history > 0 ? history : 1), sizeof *t->hist_len);
	t->tab = calloc((size_t)cols, 1);
	if (!t->line || !t->other || !t->hist || !t->hist_len || !t->tab)
		abort();
	for (int y = 0; y < rows; y++)
		if (!(t->line[y] = new_line(t, cols)) || !(t->other[y] = new_line(t, cols)))
			abort();
	t->fg = t->bg = COL_DEFAULT;
	t->bot = rows - 1;
	t->mode = M_WRAP;
	t->g[0] = t->g[1] = 'B';
	set_tabs(t, 0);
	return t;
}

/* another size. The lines keep what they have (cut or filled out at their ends); with fewer rows the top ones
 * scroll off into what's kept, enough to keep the cursor on the screen: the main screen's too, where the cursor will be
 * again, while a program has the alternate one. */
void term_resize(Term *t, int cols, int rows)
{
	if (cols < 2 || rows < 1 || (cols == t->cols && rows == t->rows))
		return;
	int drop = t->y >= rows ? t->y - rows + 1 : 0;
	int hidden = t->alt && t->saved[0].y >= rows ? t->saved[0].y - rows + 1 : 0;
	for (int i = 0; i < (t->alt ? hidden : drop); i++)
		remember(t, t->alt ? t->other[i] : t->line[i]);
	t->saved[0].y -= hidden;
	for (int s = 0; s < 2; s++) {
		Cell **old = s ? t->other : t->line, **nw = calloc((size_t)rows, sizeof *nw);
		int shift = s == 0 ? drop : hidden;
		if (!nw)
			abort();
		for (int y = 0; y < rows; y++) {
			if (!(nw[y] = new_line(t, cols)))
				abort();
			if (y + shift < t->rows)
				memcpy(nw[y], old[y + shift], (size_t)(cols < t->cols ? cols : t->cols) * sizeof **nw);
		}
		for (int y = 0; y < t->rows; y++)
			free(old[y]);
		free(old);
		if (s)
			t->other = nw;
		else
			t->line = nw;
	}
	unsigned char *tab = realloc(t->tab, (size_t)cols);
	if (!tab)
		abort();
	t->tab = tab;
	int was = t->cols;
	t->cols = cols, t->rows = rows;
	if (cols > was)
		set_tabs(t, was);
	t->y -= drop;
	if (t->x >= cols)
		t->x = cols - 1;
	if (t->y >= rows)
		t->y = rows - 1;
	t->top = 0, t->bot = rows - 1;
	t->wrap_next = 0;
	for (int s = 0; s < 2; s++) {
		if (t->saved[s].x >= cols)
			t->saved[s].x = cols - 1;
		if (t->saved[s].y >= rows)
			t->saved[s].y = rows - 1;
	}
}

int term_cols(const Term *t) { return t->cols; }
int term_rows(const Term *t) { return t->rows; }
long term_first(const Term *t) { return t->first; }
long term_top(const Term *t) { return t->first + t->hist_n; }
int term_app_cursor(const Term *t) { return (t->mode & M_APP_CURSOR) != 0; }
int term_bracketed(const Term *t) { return (t->mode & M_BRACKET) != 0; }
int term_mouse(const Term *t) { return t->mouse; }
int term_mouse_sgr(const Term *t) { return (t->mode & M_SGR) != 0; }
int term_alt_screen(const Term *t) { return t->alt; }

const Cell *term_line(const Term *t, long line, int *n)
{
	long i = line - t->first;
	*n = 0;
	if (i < 0 || i >= t->hist_n + t->rows)
		return NULL;
	if (i < t->hist_n) {
		int at = (int)((t->hist_at + i) % t->hist_max);
		*n = t->hist_len[at];
		return t->hist[at];
	}
	*n = t->cols;
	return t->line[i - t->hist_n];
}

void term_cursor(const Term *t, int *x, int *y, int *visible)
{
	*x = t->x, *y = t->y, *visible = !(t->mode & M_HIDE);
}

void term_clear_history(Term *t)
{
	for (int i = 0; i < t->hist_n; i++)
		free(t->hist[(t->hist_at + i) % t->hist_max]);
	t->first += t->hist_n;
	t->hist_n = t->hist_at = 0;
}

const char *term_title(Term *t)
{
	if (!t->title_new)
		return NULL;
	t->title_new = 0;
	return t->title;
}

int term_bell(Term *t)
{
	int b = t->bell;
	t->bell = 0;
	return b;
}

/* ----- the cursor ----- */

static void move_to(Term *t, int x, int y)
{
	int lo = t->mode & M_ORIGIN ? t->top : 0, hi = t->mode & M_ORIGIN ? t->bot : t->rows - 1;
	t->x = x < 0 ? 0 : x >= t->cols ? t->cols - 1 : x;
	t->y = y < lo ? lo : y > hi ? hi : y;
	t->wrap_next = 0;
}

static void line_feed(Term *t)
{
	if (t->y == t->bot)
		scroll_up(t, t->top, t->bot, 1);
	else if (t->y < t->rows - 1)
		t->y++;
	t->wrap_next = 0;
}

static void reverse_feed(Term *t)
{
	if (t->y == t->top)
		scroll_down(t, t->top, t->bot, 1);
	else if (t->y > 0)
		t->y--;
	t->wrap_next = 0;
}

static void save_cursor(Term *t)
{
	t->saved[t->alt] = (Saved){t->x, t->y, t->fg, t->bg, t->attr, {t->g[0], t->g[1]}, t->gl, (t->mode & M_ORIGIN) != 0};
}

static void restore_cursor(Term *t)
{
	const Saved *s = &t->saved[t->alt];
	t->fg = s->fg, t->bg = s->bg, t->attr = s->attr;
	t->g[0] = s->g[0] ? s->g[0] : 'B', t->g[1] = s->g[1] ? s->g[1] : 'B', t->gl = s->gl;
	t->mode = (t->mode & ~(unsigned)M_ORIGIN) | (s->origin ? M_ORIGIN : 0);
	t->x = s->x < t->cols ? s->x : t->cols - 1;
	t->y = s->y < t->rows ? s->y : t->rows - 1;
	t->wrap_next = 0;
}

static void use_alt(Term *t, int on, int clear)
{
	if (on == t->alt)
		return;
	Cell **l = t->line;
	t->line = t->other;
	t->other = l;
	t->alt = on;
	if (on && clear)
		for (int y = 0; y < t->rows; y++)
			clear_cells(t, y, 0, t->cols);
	t->wrap_next = 0;
}

/* ----- writing ----- */

/* the VT100's line-drawing set: what '`' to '~' stand for in it */
static const uint16_t drawing[] = {
	0x25c6, 0x2592, 0x2409, 0x240c, 0x240d, 0x240a, 0x00b0, 0x00b1, 0x2424, 0x240b, 0x2518, 0x2510, 0x250c, 0x2514, 0x253c,
	0x23ba, 0x23bb, 0x2500, 0x23bc, 0x23bd, 0x251c, 0x2524, 0x2534, 0x252c, 0x2502, 0x2264, 0x2265, 0x03c0, 0x2260, 0x00a3,
	0x00b7};

static void put(Term *t, uint32_t c)
{
	if (c < 0x80 && t->g[t->gl] == '0' && c >= '`' && c <= '~')
		c = drawing[c - '`'];
	int w = c < 0x80 ? 1 : wcwidth((wchar_t)c);
	if (w == 0)
		return;   /* (a combining mark: the cells hold one character each) */
	if (w < 0)
		w = 1;
	if (t->wrap_next && (t->mode & M_WRAP)) {
		t->x = 0;
		line_feed(t);
	}
	t->wrap_next = 0;
	if (w == 2 && t->x == t->cols - 1) {   /* (no room for both halves: it goes to the next line) */
		if (!(t->mode & M_WRAP))
			return;
		t->line[t->y][t->x] = blank(t);
		t->x = 0;
		line_feed(t);
	}
	Cell *l = t->line[t->y];
	if (t->mode & M_INSERT) {
		memmove(&l[t->x + w], &l[t->x], (size_t)(t->cols - t->x - w > 0 ? t->cols - t->x - w : 0) * sizeof *l);
	}
	/* (half of a wide character written over: the other half goes with it) */
	if (l[t->x].c == CELL_RIGHT && t->x > 0)
		l[t->x - 1].c = ' ', l[t->x - 1].attr &= (uint8_t)~A_WIDE;
	if (t->x + w < t->cols && l[t->x + w].c == CELL_RIGHT)
		l[t->x + w].c = ' ';
	l[t->x] = (Cell){c, t->fg, t->bg, (uint8_t)((t->attr & ~A_WIDE) | (w == 2 ? A_WIDE : 0))};
	if (w == 2)
		l[t->x + 1] = (Cell){CELL_RIGHT, t->fg, t->bg, (uint8_t)(t->attr & ~A_WIDE)};
	t->last = c;
	if (t->x + w >= t->cols)
		t->x = t->cols - 1, t->wrap_next = 1;
	else
		t->x += w;
}

static void control(Term *t, unsigned char c)
{
	switch (c) {
	case 7: t->bell = 1; break;
	case 8:
		if (t->x > 0)
			t->x--;
		t->wrap_next = 0;
		break;
	case 9:
		do
			t->x++;
		while (t->x < t->cols - 1 && !t->tab[t->x]);
		if (t->x >= t->cols)
			t->x = t->cols - 1;
		break;
	case 10: case 11: case 12:
		line_feed(t);
		if (t->mode & M_NEWLINE)
			t->x = 0;
		break;
	case 13: t->x = 0, t->wrap_next = 0; break;
	case 14: t->gl = 1; break;
	case 15: t->gl = 0; break;
	default: break;
	}
}

/* ----- CSI: ESC [ numbers ; ... letter ----- */

static int P(const Term *t, int i, int dflt)
{
	return i < t->npar && t->par[i] > 0 ? t->par[i] : dflt;
}

static void answer(Term *t, const char *s)
{
	if (t->out)
		t->out(s, strlen(s));
}

/* ESC [ ... m: how what's written next looks */
static void sgr(Term *t)
{
	if (t->npar == 0)
		t->par[t->npar++] = 0;
	for (int i = 0, parts; i < t->npar; i += 1 + parts) {
		int p = t->par[i];
		for (parts = 0; i + parts + 1 < t->npar && t->sub >> (i + parts + 1) & 1;)
			parts++;
		if (p == 0)
			t->attr = 0, t->fg = t->bg = COL_DEFAULT;
		else if (p == 1) t->attr |= A_BOLD;
		else if (p == 2) t->attr |= A_DIM;
		else if (p == 3) t->attr |= A_ITALIC;
		else if (p == 4)   /* (4:0 none, 4:3 a wavy one...) */
			t->attr = parts && !t->par[i + 1] ? t->attr & (uint8_t)~A_UNDER : t->attr | A_UNDER;
		else if (p == 7) t->attr |= A_REVERSE;
		else if (p == 8) t->attr |= A_INVISIBLE;
		else if (p == 9) t->attr |= A_STRIKE;
		else if (p == 21 || p == 24) t->attr &= (uint8_t)~A_UNDER;
		else if (p == 22) t->attr &= (uint8_t)~(A_BOLD | A_DIM);
		else if (p == 23) t->attr &= (uint8_t)~A_ITALIC;
		else if (p == 27) t->attr &= (uint8_t)~A_REVERSE;
		else if (p == 28) t->attr &= (uint8_t)~A_INVISIBLE;
		else if (p == 29) t->attr &= (uint8_t)~A_STRIKE;
		else if (p >= 30 && p <= 37) t->fg = (uint32_t)(p - 30);
		else if (p >= 40 && p <= 47) t->bg = (uint32_t)(p - 40);
		else if (p >= 90 && p <= 97) t->fg = (uint32_t)(p - 90 + 8);
		else if (p >= 100 && p <= 107) t->bg = (uint32_t)(p - 100 + 8);
		else if (p == 39) t->fg = COL_DEFAULT;
		else if (p == 49) t->bg = COL_DEFAULT;
		else if (p == 38 || p == 48 || p == 58) {   /* 38;5;N one of the 256, 38;2;R;G;B any (38:2:SPACE:R:G:B too) */
			uint32_t col = COL_DEFAULT;
			int left = parts ? parts : t->npar - i - 1, at = i + 2 + (parts > 4);
			if (left >= 2 && t->par[i + 1] == 5)
				col = (uint32_t)(t->par[i + 2] & 255), left = 2;
			else if (left >= 4 && t->par[i + 1] == 2) {
				col = COL_RGB | (uint32_t)((t->par[at] & 255) << 16 | (t->par[at + 1] & 255) << 8 | (t->par[at + 2] & 255));
				left = 4;
			}
			parts = parts ? parts : left;
			if (p == 38)
				t->fg = col;
			else if (p == 48)   /* (58: an underline's own colour, which ours don't have) */
				t->bg = col;
		}
	}
}

/* ESC [ ? N h or l: the private modes */
static void private_mode(Term *t, int p, int on)
{
	unsigned bit = 0;
	switch (p) {
	case 1: bit = M_APP_CURSOR; break;
	case 6:
		t->mode = on ? t->mode | M_ORIGIN : t->mode & ~(unsigned)M_ORIGIN;
		move_to(t, 0, on ? t->top : 0);
		return;
	case 7: bit = M_WRAP; break;
	case 25: t->mode = on ? t->mode & ~(unsigned)M_HIDE : t->mode | M_HIDE; return;
	case 47: case 1047: use_alt(t, on, 0); return;
	case 1048:
		if (on)
			save_cursor(t);
		else
			restore_cursor(t);
		return;
	case 1049:   /* the alternate screen, the cursor kept for coming back */
		if (on)
			save_cursor(t), use_alt(t, 1, 1);
		else
			use_alt(t, 0, 0), restore_cursor(t);
		return;
	case 1000: case 1002: case 1003: t->mouse = on ? p : 0; return;
	case 1006: bit = M_SGR; break;
	case 2004: bit = M_BRACKET; break;
	default: return;
	}
	t->mode = on ? t->mode | bit : t->mode & ~bit;
}

static void csi(Term *t, char f)
{
	Cell *l = t->line[t->y];
	int n = P(t, 0, 1), room;
	if (t->lead == '?') {
		if (f == 'h' || f == 'l')
			for (int i = 0; i < t->npar; i++)
				private_mode(t, t->par[i], f == 'h');
		return;
	}
	if (t->lead == '>') {
		if (f == 'c')
			answer(t, "\033[>0;136;0c");   /* (which terminal: a VT100 of xterm's kind) */
		return;
	}
	if (t->lead || (t->inter && !(t->inter == ' ' && f == 'q')))
		return;
	switch (f) {
	case 'A': move_to(t, t->x, t->y - n < t->top && t->y >= t->top ? t->top : t->y - n); break;
	case 'B': case 'e': move_to(t, t->x, t->y + n > t->bot && t->y <= t->bot ? t->bot : t->y + n); break;
	case 'C': case 'a': move_to(t, t->x + n, t->y); break;
	case 'D': move_to(t, t->x - n, t->y); break;
	case 'E': move_to(t, 0, t->y + n); break;
	case 'F': move_to(t, 0, t->y - n); break;
	case 'G': case '`': move_to(t, n - 1, t->y); break;
	case 'd': move_to(t, t->x, n - 1 + (t->mode & M_ORIGIN ? t->top : 0)); break;
	case 'H': case 'f': move_to(t, P(t, 1, 1) - 1, n - 1 + (t->mode & M_ORIGIN ? t->top : 0)); break;
	case 'I':
		while (n-- > 0)
			control(t, 9);
		break;
	case 'Z':
		while (n-- > 0 && t->x > 0)
			do
				t->x--;
			while (t->x > 0 && !t->tab[t->x]);
		break;
	case 'J':   /* erase: from the cursor down, up to it, everything, what's scrolled off too */
		n = P(t, 0, 0);
		if (n == 0) {
			clear_cells(t, t->y, t->x, t->cols);
			for (int y = t->y + 1; y < t->rows; y++)
				clear_cells(t, y, 0, t->cols);
		} else if (n == 1) {
			for (int y = 0; y < t->y; y++)
				clear_cells(t, y, 0, t->cols);
			clear_cells(t, t->y, 0, t->x + 1);
		} else if (n == 2 || n == 3) {
			for (int y = 0; y < t->rows; y++)
				clear_cells(t, y, 0, t->cols);
			if (n == 3)
				term_clear_history(t);
		}
		t->wrap_next = 0;
		break;
	case 'K':
		n = P(t, 0, 0);
		clear_cells(t, t->y, n == 0 ? t->x : 0, n == 1 ? t->x + 1 : t->cols);
		t->wrap_next = 0;
		break;
	case 'L':
		if (t->y >= t->top && t->y <= t->bot)
			scroll_down(t, t->y, t->bot, n), t->x = 0;
		break;
	case 'M':
		if (t->y >= t->top && t->y <= t->bot) {
			int alt = t->alt;
			t->alt = 1;   /* (lines deleted aren't lines scrolled off: not kept) */
			scroll_up(t, t->y, t->bot, n);
			t->alt = alt;
			t->x = 0;
		}
		break;
	case '@':
		room = t->cols - t->x;
		n = n > room ? room : n;
		memmove(&l[t->x + n], &l[t->x], (size_t)(room - n) * sizeof *l);
		clear_cells(t, t->y, t->x, t->x + n);
		break;
	case 'P':
		room = t->cols - t->x;
		n = n > room ? room : n;
		memmove(&l[t->x], &l[t->x + n], (size_t)(room - n) * sizeof *l);
		clear_cells(t, t->y, t->cols - n, t->cols);
		break;
	case 'X': clear_cells(t, t->y, t->x, t->x + n); break;
	case 'S': scroll_up(t, t->top, t->bot, n); break;
	case 'T': scroll_down(t, t->top, t->bot, n); break;
	case 'b':
		for (n = n > 4096 ? 4096 : n; n-- > 0 && t->last;)
			put(t, t->last);
		break;
	case 'm': sgr(t); break;
	case 'h': case 'l':
		for (int i = 0; i < t->npar; i++) {
			unsigned bit = t->par[i] == 4 ? M_INSERT : t->par[i] == 20 ? M_NEWLINE : 0;
			t->mode = f == 'h' ? t->mode | bit : t->mode & ~bit;
		}
		break;
	case 'r': {
		int top = n - 1, bot = P(t, 1, t->rows) - 1;
		if (bot >= t->rows)
			bot = t->rows - 1;
		if (top < bot)
			t->top = top, t->bot = bot;
		move_to(t, 0, t->mode & M_ORIGIN ? t->top : 0);
		break;
	}
	case 's': save_cursor(t); break;
	case 'u': restore_cursor(t); break;
	case 'g':
		if (P(t, 0, 0) == 0)
			t->tab[t->x] = 0;
		else if (P(t, 0, 0) == 3)
			memset(t->tab, 0, (size_t)t->cols);
		break;
	case 'c':
		if (P(t, 0, 0) == 0)
			answer(t, "\033[?62;22c");   /* (what it is: a VT220 with colour) */
		break;
	case 'n':
		if (P(t, 0, 0) == 5)
			answer(t, "\033[0n");
		else if (P(t, 0, 0) == 6) {   /* (where the cursor is) */
			char r[32];
			snprintf(r, sizeof r, "\033[%d;%dR", t->y + 1 - (t->mode & M_ORIGIN ? t->top : 0), t->x + 1);
			answer(t, r);
		}
		break;
	default: break;
	}
}

/* ESC ] N ; text BEL: the window's title (0 and 2); the others aren't ours to do */
static void osc(Term *t)
{
	t->osc[t->osc_n] = 0;
	char *semi = strchr(t->osc, ';');
	int n = atoi(t->osc);
	if (semi && (n == 0 || n == 2)) {
		snprintf(t->title, sizeof t->title, "%s", semi + 1);
		t->title_new = 1;
	}
}

static void reset(Term *t)
{
	use_alt(t, 0, 0);
	t->attr = 0, t->fg = t->bg = COL_DEFAULT;
	t->mode = M_WRAP, t->mouse = 0;
	t->top = 0, t->bot = t->rows - 1;
	t->g[0] = t->g[1] = 'B', t->gl = 0;
	for (int y = 0; y < t->rows; y++)
		clear_cells(t, y, 0, t->cols);
	set_tabs(t, 0);
	move_to(t, 0, 0);
	memset(t->saved, 0, sizeof t->saved);
}

static void escape(Term *t, unsigned char c)
{
	t->state = S_GROUND;
	switch (c) {
	case '[':
		t->state = S_CSI;
		t->npar = 0, t->par_seen = 0, t->lead = 0, t->inter = 0, t->sub = 0;
		memset(t->par, 0, sizeof t->par);
		break;
	case ']': t->state = S_OSC, t->osc_n = 0; break;
	case 'P': case '^': case '_': case 'X': t->state = S_STRING; break;   /* (strings for other devices: skipped) */
	case '(': case ')': t->state = S_CHARSET, t->charset_slot = c == ')'; break;
	case '*': case '+': case '#': case '%': case ' ': t->state = S_SKIP1; break;
	case '7': save_cursor(t); break;
	case '8': restore_cursor(t); break;
	case 'D': line_feed(t); break;
	case 'E': t->x = 0, line_feed(t); break;
	case 'M': reverse_feed(t); break;
	case 'H': t->tab[t->x] = 1; break;
	case 'c': reset(t); break;
	case '=': t->mode |= M_APP_KEYPAD; break;
	case '>': t->mode &= ~(unsigned)M_APP_KEYPAD; break;
	default: break;
	}
}

static void byte(Term *t, unsigned char c)
{
	/* (the controls work in the middle of a sequence; ESC begins another, CAN and SUB give one up) */
	if (t->state != S_OSC && t->state != S_STRING && t->state != S_OSC_ESC && t->state != S_STRING_ESC) {
		if (c == 0x1b) {
			t->state = S_ESC;
			return;
		}
		if (c == 0x18 || c == 0x1a) {
			t->state = S_GROUND;
			return;
		}
		if (c < 0x20) {
			control(t, c);
			return;
		}
		if (c == 0x7f)
			return;
	}
	switch (t->state) {
	case S_ESC: escape(t, c); break;
	case S_CSI:
		if (c >= '0' && c <= '9') {
			if (t->npar == 0)
				t->npar = 1;
			if (t->npar <= 16 && t->par[t->npar - 1] < 100000)
				t->par[t->npar - 1] = t->par[t->npar - 1] * 10 + (c - '0');
			t->par_seen = 1;
		} else if (c == ';' || c == ':') {
			if (t->npar == 0)
				t->npar = 1;
			if (t->npar < 16) {
				t->sub |= (unsigned)(c == ':') << t->npar;
				t->npar++;
			}
		} else if (c >= '<' && c <= '?')
			t->lead = (char)c;
		else if (c >= ' ' && c <= '/')
			t->inter = (char)c;
		else if (c >= '@' && c <= '~') {
			t->state = S_GROUND;
			csi(t, (char)c);
		} else
			t->state = S_GROUND;
		break;
	case S_OSC:
		if (c == 7)
			osc(t), t->state = S_GROUND;
		else if (c == 0x1b)
			t->state = S_OSC_ESC;
		else if (t->osc_n < (int)sizeof t->osc - 1)
			t->osc[t->osc_n++] = (char)c;
		break;
	case S_OSC_ESC:   /* (ESC \ ends it as well) */
		osc(t);
		t->state = S_GROUND;
		if (c != '\\')
			escape(t, c);
		break;
	case S_STRING:
		if (c == 0x1b)
			t->state = S_STRING_ESC;
		else if (c == 7)
			t->state = S_GROUND;
		break;
	case S_STRING_ESC: t->state = c == '\\' ? S_GROUND : S_STRING; break;
	case S_CHARSET: t->g[t->charset_slot] = c, t->state = S_GROUND; break;
	case S_SKIP1: t->state = S_GROUND; break;
	default: break;
	}
}

void term_feed(Term *t, const char *s, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (t->state != S_GROUND) {
			byte(t, c);
			continue;
		}
		/* text: UTF-8 put together (a byte out of place: the replacement character, and read again) */
		if (t->u_left) {
			if ((c & 0xc0) == 0x80) {
				t->u = t->u << 6 | (c & 0x3f);
				if (--t->u_left == 0)
					put(t, t->u >= 0x80 && t->u < 0x110000 && (t->u < 0xd800 || t->u > 0xdfff) ? t->u : 0xfffd);
				continue;
			}
			t->u_left = 0;
			put(t, 0xfffd);
		}
		if (c < 0x20 || c == 0x7f)
			byte(t, c);
		else if (c < 0x80)
			put(t, c);
		else if ((c & 0xe0) == 0xc0)
			t->u = c & 0x1f, t->u_left = 1;
		else if ((c & 0xf0) == 0xe0)
			t->u = c & 0x0f, t->u_left = 2;
		else if ((c & 0xf8) == 0xf0)
			t->u = c & 0x07, t->u_left = 3;
		else
			put(t, 0xfffd);
	}
}
