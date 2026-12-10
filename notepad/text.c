/* Notepad's text. The bytes are in a gap buffer (the gap kept where the typing is, so typing moves nothing); the
 * lines' starts are an array kept up to date by each change, so that going to a line is a look-up and finding a
 * position's line a binary search. Each change is a step to undo: the bytes it removed and the ones it put in.
 * Characters typed one after another are one step, up to the end of a word. */
#define _GNU_SOURCE
#include "text.h"

#include <emmintrin.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wctype.h>

typedef struct {
	size_t pos;
	char *del, *ins;
	size_t ndel, nins;
	unsigned id;
	int typing;
	long at;               /* (ms: typing after a pause is a new step) */
} Step;

struct Text {
	char *b;
	size_t gs, ge, cap;    /* (the gap: gs..ge) */
	size_t *ls;            /* (each line's start) */
	int nl, lcap;
	Step *undo, *redo;
	int nundo, nredo, cundo, credo;
	unsigned next_id, saved_id;
	int broken;            /* (the next character typed starts a step of its own) */
	unsigned version;      /* (one more with every change: what's worked out from the text is kept until then) */
	void (*watch)(void *arg, int line, int removed, int added);
	void *watch_arg;
};

static long ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

Text *text_new(void)
{
	Text *t = calloc(1, sizeof *t);
	if (!t)
		return NULL;
	t->cap = 4096;
	t->b = malloc(t->cap);
	t->lcap = 64;
	t->ls = malloc(sizeof *t->ls * (size_t)t->lcap);
	if (!t->b || !t->ls) {
		free(t->b);
		free(t->ls);
		free(t);
		return NULL;
	}
	t->gs = 0, t->ge = t->cap;
	t->ls[0] = 0, t->nl = 1;
	return t;
}

static void steps_free(Step *v, int *n)
{
	for (int i = 0; i < *n; i++)
		free(v[i].del), free(v[i].ins);
	*n = 0;
}

void text_free(Text *t)
{
	if (!t)
		return;
	steps_free(t->undo, &t->nundo);
	steps_free(t->redo, &t->nredo);
	free(t->undo);
	free(t->redo);
	free(t->b);
	free(t->ls);
	free(t);
}

size_t text_len(const Text *t) { return t->cap - (t->ge - t->gs); }
int text_lines(const Text *t) { return t->nl; }

char text_at(const Text *t, size_t pos)
{
	return pos < t->gs ? t->b[pos] : t->b[pos + (t->ge - t->gs)];
}

size_t text_line_start(const Text *t, int line)
{
	return line <= 0 ? 0 : line >= t->nl ? text_len(t) : t->ls[line];
}

size_t text_line_end(const Text *t, int line)
{
	if (line + 1 >= t->nl)
		return text_len(t);
	return t->ls[line + 1] - 1;
}

int text_line_of(const Text *t, size_t pos)
{
	int lo = 0, hi = t->nl - 1;
	while (lo < hi) {
		int mid = (lo + hi + 1) / 2;
		if (t->ls[mid] <= pos)
			lo = mid;
		else
			hi = mid - 1;
	}
	return lo;
}

static void copy_out(const Text *t, size_t from, size_t to, char *o)
{
	if (from < t->gs) {
		size_t a = to < t->gs ? to : t->gs;
		memcpy(o, t->b + from, a - from);
		o += a - from;
		from = a;
	}
	if (from < to)
		memcpy(o, t->b + from + (t->ge - t->gs), to - from);
}

char *text_get(const Text *t, size_t from, size_t to)
{
	size_t len = text_len(t);
	if (to > len)
		to = len;
	if (from > to)
		from = to;
	char *o = malloc(to - from + 1);
	if (!o)
		return NULL;
	copy_out(t, from, to, o);
	o[to - from] = 0;
	return o;
}

unsigned text_char(const Text *t, size_t pos, size_t *next)
{
	size_t len = text_len(t);
	if (pos >= len) {
		*next = len;
		return 0;
	}
	unsigned char c = (unsigned char)text_at(t, pos);
	int n = c < 0x80 ? 0 : c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
	unsigned cp = n == 0 ? c : n == 1 ? c & 0x1f : n == 2 ? c & 0x0f : c & 0x07;
	size_t p = pos + 1;
	for (int i = 0; i < n && p < len; i++, p++) {
		unsigned char k = (unsigned char)text_at(t, p);
		if ((k & 0xc0) != 0x80)
			break;
		cp = cp << 6 | (k & 0x3f);
	}
	*next = p;
	return cp;
}

size_t text_prev(const Text *t, size_t pos)
{
	if (!pos)
		return 0;
	size_t p = pos - 1;
	for (int i = 0; i < 3 && p > 0 && ((unsigned char)text_at(t, p) & 0xc0) == 0x80; i++)
		p--;
	return p;
}

unsigned text_version(const Text *t) { return t->version; }

/* the text is two runs of bytes, either side of the gap: the part of from..to in each */
static void halves(const Text *t, size_t from, size_t to, const char **a, size_t *an, const char **b, size_t *bn)
{
	size_t len = text_len(t);
	if (to > len)
		to = len;
	if (from > to)
		from = to;
	size_t a_end = to < t->gs ? to : t->gs;
	*a = t->b + from, *an = from < a_end ? a_end - from : 0;
	size_t b_from = from > t->gs ? from : t->gs;
	*b = t->b + b_from + (t->ge - t->gs), *bn = b_from < to ? to - b_from : 0;
}

/* how many characters n bytes of UTF-8 hold: every byte but the ones that continue a character, sixteen at a time */
static size_t count_run(const char *p, size_t n)
{
	size_t i = 0, cont = 0;
	const __m128i hi = _mm_set1_epi8((char)0xc0), mark = _mm_set1_epi8((char)0x80);
	for (; i + 16 <= n; i += 16) {
		__m128i v = _mm_loadu_si128((const __m128i *)(p + i));
		cont += (size_t)__builtin_popcount((unsigned)_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_and_si128(v, hi), mark)));
	}
	for (; i < n; i++)
		cont += ((unsigned char)p[i] & 0xc0) == 0x80;
	return n - cont;
}

size_t text_count(const Text *t, size_t from, size_t to)
{
	const char *a, *b;
	size_t an, bn;
	halves(t, from, to, &a, &an, &b, &bn);
	return count_run(a, an) + count_run(b, bn);
}

/* ---------- changing ---------- */

static int room(Text *t, size_t need)
{
	if (t->ge - t->gs >= need)
		return 0;
	size_t len = text_len(t), cap = t->cap;
	while (cap - len < need + 1024)
		cap = cap * 2;
	char *b = malloc(cap);
	if (!b)
		return -1;
	size_t tail = t->cap - t->ge;
	memcpy(b, t->b, t->gs);
	memcpy(b + cap - tail, t->b + t->ge, tail);
	free(t->b);
	t->b = b;
	t->ge = cap - tail;
	t->cap = cap;
	return 0;
}

static void gap_to(Text *t, size_t pos)
{
	if (pos < t->gs) {
		size_t n = t->gs - pos;
		memmove(t->b + t->ge - n, t->b + pos, n);
		t->gs -= n, t->ge -= n;
	} else if (pos > t->gs) {
		size_t n = pos - t->gs;
		memmove(t->b + t->gs, t->b + t->ge, n);
		t->gs += n, t->ge += n;
	}
}

static int lines_room(Text *t, int more)
{
	if (t->nl + more <= t->lcap)
		return 0;
	int cap = t->lcap;
	while (cap < t->nl + more)
		cap *= 2;
	size_t *l = realloc(t->ls, sizeof *l * (size_t)cap);
	if (!l)
		return -1;
	t->ls = l, t->lcap = cap;
	return 0;
}

/* the change itself: no step kept */
static int apply(Text *t, size_t from, size_t to, const char *s, size_t n)
{
	size_t len = text_len(t);
	if (to > len)
		to = len;
	if (from > to)
		from = to;
	int nnl = 0;
	const __m128i vnl = _mm_set1_epi8('\n');
	size_t i = 0;
	for (; i + 16 <= n; i += 16)
		nnl += __builtin_popcount((unsigned)_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_loadu_si128((const __m128i *)(s + i)), vnl)));
	for (; i < n; i++)
		nnl += s[i] == '\n';
	if (room(t, n) || lines_room(t, nnl))
		return -1;
	int l0 = text_line_of(t, from);
	/* the lines that started inside what's removed go; those after move */
	int a = l0 + 1, b = a;
	while (b < t->nl && t->ls[b] <= to)
		b++;
	int removed = b - a;
	memmove(t->ls + a + nnl, t->ls + b, sizeof *t->ls * (size_t)(t->nl - b));
	t->nl += nnl - removed;
	int64_t shift = (int64_t)n - (int64_t)(to - from);
	if (shift != 0) {
		int j = a + nnl;
		__m128i vsh = _mm_set1_epi64x(shift);
		for (; j + 2 <= t->nl; j += 2) {
			__m128i v = _mm_loadu_si128((const __m128i *)(t->ls + j));
			_mm_storeu_si128((__m128i *)(t->ls + j), _mm_add_epi64(v, vsh));
		}
		for (; j < t->nl; j++)
			t->ls[j] = (size_t)((int64_t)t->ls[j] + shift);
	}
	if (nnl) {
		size_t k = (size_t)a;
		i = 0;
		for (; i + 16 <= n; i += 16) {
			unsigned m = (unsigned)_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_loadu_si128((const __m128i *)(s + i)), vnl));
			while (m) {
				int bit = __builtin_ctz(m);
				t->ls[k++] = from + i + (size_t)bit + 1;
				m &= m - 1;
			}
		}
		for (; i < n; i++)
			if (s[i] == '\n')
				t->ls[k++] = from + i + 1;
	}
	gap_to(t, from);
	t->version++;
	t->ge += to - from;   /* (removed: into the gap) */
	memcpy(t->b + t->gs, s, n);
	t->gs += n;
	if (t->watch)
		t->watch(t->watch_arg, l0, 1 + removed, 1 + nnl);
	return 0;
}

static int push(Step **v, int *n, int *cap, Step s)
{
	if (*n == *cap) {
		int c = *cap ? *cap * 2 : 64;
		Step *nv = realloc(*v, sizeof *nv * (size_t)c);
		if (!nv)
			return -1;
		*v = nv, *cap = c;
	}
	(*v)[(*n)++] = s;
	return 0;
}

static int word_char(unsigned c)
{
	return c == '_' || iswalnum((wint_t)c);
}

void text_replace(Text *t, size_t from, size_t to, const char *s, size_t n, int typing)
{
	size_t len = text_len(t);
	if (to > len)
		to = len;
	if (from > to)
		from = to;
	if (from == to && !n)
		return;
	long now = ms();
	Step *last = t->nundo ? &t->undo[t->nundo - 1] : NULL;
	/* (one more character typed: the same step, until a space follows a word, or a pause) */
	if (typing && last && last->typing && !t->broken && from == to && last->pos + last->nins == from &&
	    now - last->at < 3000 && !t->nredo) {
		unsigned char prev = last->nins ? (unsigned char)last->ins[last->nins - 1] : 0;
		int ends_word = (s[0] == ' ' || s[0] == '\n' || s[0] == '\t') && prev != ' ' && prev != '\n' && prev != '\t';
		if (!ends_word) {
			char *ins = realloc(last->ins, last->nins + n);
			if (ins && !apply(t, from, to, s, n)) {
				memcpy(ins + last->nins, s, n);
				last->ins = ins;
				last->nins += n;
				last->at = now;
				return;
			}
			if (ins)
				last->ins = ins;
		}
	}
	Step st = {from, NULL, NULL, to - from, n, ++t->next_id, typing, now};
	st.del = text_get(t, from, to);
	st.ins = malloc(n ? n : 1);
	if (!st.del || !st.ins || apply(t, from, to, s, n)) {
		free(st.del), free(st.ins);
		return;
	}
	memcpy(st.ins, s, n);
	if (push(&t->undo, &t->nundo, &t->cundo, st)) {
		free(st.del), free(st.ins);
		return;
	}
	steps_free(t->redo, &t->nredo);
	t->broken = 0;
}

void text_set(Text *t, const char *s, size_t n)
{
	steps_free(t->undo, &t->nundo);
	steps_free(t->redo, &t->nredo);
	t->gs = 0, t->ge = t->cap;   /* (all of it gap) */
	t->nl = 1, t->ls[0] = 0;
	void (*w)(void *, int, int, int) = t->watch;
	t->watch = NULL;
	apply(t, 0, 0, s, n);
	t->watch = w;
	if (w)
		w(t->watch_arg, 0, -1, t->nl);   /* (-1: all of it new) */
	t->next_id++;
	t->saved_id = 0;   /* (the state with no steps: as opened) */
	t->broken = 1;
}

static unsigned state(const Text *t)
{
	return t->nundo ? t->undo[t->nundo - 1].id : 0;
}

int text_undo(Text *t, size_t *from, size_t *to)
{
	if (!t->nundo)
		return 0;
	Step st = t->undo[t->nundo - 1];
	if (apply(t, st.pos, st.pos + st.nins, st.del, st.ndel))
		return 0;
	t->nundo--;
	if (push(&t->redo, &t->nredo, &t->credo, st))
		free(st.del), free(st.ins);
	*from = st.pos, *to = st.pos + st.ndel;
	t->broken = 1;
	return 1;
}

int text_redo(Text *t, size_t *from, size_t *to)
{
	if (!t->nredo)
		return 0;
	Step st = t->redo[t->nredo - 1];
	if (apply(t, st.pos, st.pos + st.ndel, st.ins, st.nins))
		return 0;
	t->nredo--;
	if (push(&t->undo, &t->nundo, &t->cundo, st))
		free(st.del), free(st.ins);
	*from = st.pos, *to = st.pos + st.nins;
	t->broken = 1;
	return 1;
}

int text_can_undo(const Text *t) { return t->nundo > 0; }
int text_can_redo(const Text *t) { return t->nredo > 0; }
void text_break_typing(Text *t) { t->broken = 1; }

void text_saved(Text *t)
{
	t->saved_id = state(t);
	t->broken = 1;
}

void text_dirty(Text *t)
{
	t->saved_id = ~0u;   /* (no state is it: changed until saved) */
}

int text_modified(const Text *t)
{
	return state(t) != t->saved_id;
}

void text_watch(Text *t, void (*changed)(void *arg, int line, int removed, int added), void *arg)
{
	t->watch = changed, t->watch_arg = arg;
}

/* ---------- finding ---------- */

/* what's at pos the text looked for? (*end: just after it) */
static int match_at(const Text *t, size_t pos, const char *w, size_t wn, int mc, size_t *end)
{
	size_t len = text_len(t);
	if (mc) {
		if (pos + wn > len)
			return 0;
		for (size_t i = 0; i < wn; i++)
			if (text_at(t, pos + i) != w[i])
				return 0;
		*end = pos + wn;
		return 1;
	}
	size_t p = pos, i = 0;
	while (i < wn) {
		if (p >= len)
			return 0;
		size_t np;
		unsigned a = text_char(t, p, &np);
		/* (the looked-for text's next character) */
		unsigned char c = (unsigned char)w[i];
		int n = c < 0x80 ? 0 : c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
		unsigned b = n == 0 ? c : n == 1 ? c & 0x1f : n == 2 ? c & 0x0f : c & 0x07;
		size_t k = i + 1;
		for (int j = 0; j < n && k < wn; j++, k++)
			b = b << 6 | ((unsigned char)w[k] & 0x3f);
		if (a != b && towlower((wint_t)a) != towlower((wint_t)b))
			return 0;
		p = np, i = k;
	}
	*end = p;
	return 1;
}

static int whole_at(const Text *t, size_t pos, size_t end)
{
	size_t nx;
	if (pos > 0 && word_char(text_char(t, text_prev(t, pos), &nx)))
		return 0;
	if (end < text_len(t) && word_char(text_char(t, end, &nx)))
		return 0;
	return 1;
}

/* the first place at or after p (before end) in a run where byte x or y is: sixteen bytes compared at a time */
static const char *next_byte(const char *p, const char *end, char x, char y)
{
	const __m128i vx = _mm_set1_epi8(x), vy = _mm_set1_epi8(y);
	for (; p + 16 <= end; p += 16) {
		__m128i v = _mm_loadu_si128((const __m128i *)p);
		int m = _mm_movemask_epi8(_mm_or_si128(_mm_cmpeq_epi8(v, vx), _mm_cmpeq_epi8(v, vy)));
		if (m)
			return p + __builtin_ctz((unsigned)m);
	}
	for (; p < end; p++)
		if (*p == x || *p == y)
			return p;
	return NULL;
}

/* the last place before p (at or after start) in a run where byte x or y is: sixteen bytes compared at a time */
static const char *prev_byte(const char *start, const char *p, char x, char y)
{
	const __m128i vx = _mm_set1_epi8(x), vy = _mm_set1_epi8(y);
	while (p - start >= 16) {
		p -= 16;
		__m128i v = _mm_loadu_si128((const __m128i *)p);
		unsigned m = (unsigned)_mm_movemask_epi8(_mm_or_si128(_mm_cmpeq_epi8(v, vx), _mm_cmpeq_epi8(v, vy)));
		if (m)
			return p + (31 - __builtin_clz(m));
	}
	while (p > start) {
		--p;
		if (*p == x || *p == y)
			return p;
	}
	return NULL;
}

static long scan(const Text *t, const char *w, size_t wn, size_t a, size_t b, int forward, int mc, int whole,
                 size_t *endp)
{
	size_t dummy, *e = endp ? endp : &dummy, end;
	/* a match starts with the first byte looked for (or, case folded, its other case when it's a plain letter);
	   an accented first letter folded may start otherwise: every character is tried then */
	unsigned char c0 = (unsigned char)w[0];
	int any = !mc && c0 >= 0x80;
	char x = (char)c0, y = (char)c0;
	if (!mc && c0 < 0x80) {
		x = (char)towlower(c0), y = (char)towupper(c0);
		if ((unsigned char)x >= 0x80 || (unsigned char)y >= 0x80)
			x = y = (char)c0;
	}
	const char *h[2];
	size_t hn[2];
	halves(t, a, b, &h[0], &hn[0], &h[1], &hn[1]);
	if (forward) {
		size_t base = a;
		for (int k = 0; k < 2; base += hn[k], k++) {
			const char *p = h[k], *pe = h[k] + hn[k];
			while (p < pe) {
				if (!any && !(p = next_byte(p, pe, x, y)))
					break;
				size_t pos = base + (size_t)(p - h[k]);
				if (((unsigned char)*p & 0xc0) != 0x80 && match_at(t, pos, w, wn, mc, &end) &&
				    (!whole || whole_at(t, pos, end))) {
					*e = end;
					return (long)pos;
				}
				p++;
			}
		}
	} else {
		for (int k = 1; k >= 0; k--) {
			size_t base = k == 1 ? a + hn[0] : a;
			const char *ps = h[k], *p = h[k] + hn[k];
			while (p > ps) {
				if (any) {
					--p;
					if (((unsigned char)*p & 0xc0) == 0x80)
						continue;
				} else if (!(p = prev_byte(ps, p, x, y)))
					break;
				size_t pos = base + (size_t)(p - ps);
				if (match_at(t, pos, w, wn, mc, &end) && (!whole || whole_at(t, pos, end))) {
					*e = end;
					return (long)pos;
				}
			}
		}
	}
	return -1;
}

long text_find(const Text *t, const char *what, size_t start, int forward, int match_case, int whole, int wrap,
               size_t *end)
{
	size_t wn = strlen(what), len = text_len(t);
	if (!wn)
		return -1;
	if (start > len)
		start = len;
	long r = forward ? scan(t, what, wn, start, len, 1, match_case, whole, end)
	                 : scan(t, what, wn, 0, start, 0, match_case, whole, end);
	if (r < 0 && wrap)
		r = forward ? scan(t, what, wn, 0, start, 1, match_case, whole, end)
		            : scan(t, what, wn, start, len, 0, match_case, whole, end);
	return r;
}
