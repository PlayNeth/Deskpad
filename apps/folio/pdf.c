/* PDFs read and written (pdf.h). The file is one run of bytes in memory: opened, its table of what's where is read, and objects are
 * parsed from it when they're wanted. A change writes the changed objects and a new table after the rest; everything parsed is then let
 * go of and read again, so nothing that was got from here is good after pdf_commit or pdf_undo. */
#define _GNU_SOURCE
#include "pdf.h"
#include "crypt.h"
#include "util.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <zlib.h>

enum { DEEP = 100, MOST = 8000000 };         /* (things within things; objects in a file) */
#define UNPACK_MAX ((size_t)400 << 20)

typedef struct { uint8_t kind; int gen; size_t off; } Entry;   /* (kind: 0 not there, 1 at off, 2 the gen-th in the stream object off, 3 free) */
typedef struct { size_t n; char what[64]; unsigned id; } Mark;
typedef struct Chunk { struct Chunk *next; size_t n, cap; } Chunk;
enum { CR_NONE, CR_RC4, CR_AES, CR_AES256 };

struct Pdf {
	uint8_t *buf;
	size_t n, cap, base, last;       /* (base: where the file's own counting starts; last: its newest table) */
	Entry *x; int nx, cx;
	Obj **obj; uint8_t *dirty, *busy; int nobj;
	Obj trailer;
	int table, rebuilt, version;     /* (table: 1 the newest one's in words, 0 a stream) */
	Chunk *mem;
	PdfPage *page; int npage, seen;  /* (seen: how many places in their tree have been looked at) */
	Mark *mark; int nmark, at; unsigned ids;
	char *password;
	int on, nkey, owner, perms, streams, strings, meta, rev;   /* (encrypted: how the streams and the strings are) */
	uint8_t key[32]; int cryptobj;
	uint8_t *gone;                   /* (while it's written anew: pages that aren't in it any more) */
	Pdf *from; int *map, nmap, (*todo)[2], ntodo, ctodo;
};

static void *room(Pdf *p, size_t n)
{
	n = (n + 15) & ~(size_t)15;
	if (!p->mem || p->mem->n + n > p->mem->cap) {
		size_t cap = n > 1 << 18 ? n : 1 << 18;
		Chunk *c = grown(NULL, sizeof *c + 16 + cap);
		c->next = p->mem, c->n = 0, c->cap = cap, p->mem = c;
	}
	char *at = (char *)(((uintptr_t)(p->mem + 1) + 15) & ~(uintptr_t)15) + p->mem->n;
	p->mem->n += n;
	return at;
}

/* ---------- bytes going out ---------- */

typedef struct { uint8_t *p; size_t n, cap; } Out;
static void put(Out *o, const void *s, size_t n)
{
	if (o->n + n + 1 > o->cap)
		o->p = grown(o->p, o->cap = (o->n + n + 1) * 3 / 2 + 256);
	memcpy(o->p + o->n, s, n), o->n += n, o->p[o->n] = 0;
}
static void puts_(Out *o, const char *s) { put(o, s, strlen(s)); }

/* ---------- parsed ---------- */

typedef struct { Pdf *p; const uint8_t *b; size_t n, at; int num, gen; } Lex;   /* (num: whose strings these are; 0: not encrypted) */

static int space(int c) { return c == 0 || c == 9 || c == 10 || c == 12 || c == 13 || c == 32; }
static int mark_(int c) { return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{' || c == '}' || c == '/' || c == '%'; }

static void skip(Lex *l)
{
	while (l->at < l->n) {
		if (space(l->b[l->at]))
			l->at++;
		else if (l->b[l->at] == '%')
			while (l->at < l->n && l->b[l->at] != 10 && l->b[l->at] != 13)
				l->at++;
		else
			break;
	}
}

static int word(Lex *l, const char *w)   /* (that word next: gone past) */
{
	size_t k = strlen(w);
	skip(l);
	if (l->n - l->at < k || memcmp(l->b + l->at, w, k) || (l->at + k < l->n && isalnum(l->b[l->at + k])))
		return 0;
	l->at += k;
	return 1;
}

static int whole(Lex *l, long long *v)
{
	skip(l);
	size_t i = l->at;
	long long r = 0;
	while (i < l->n && isdigit(l->b[i]) && r < 100000000000000000LL)
		r = r * 10 + l->b[i++] - '0';
	if (i == l->at || (i < l->n && !space(l->b[i]) && !mark_(l->b[i]) && !isalpha(l->b[i])))
		return 0;
	l->at = i, *v = r;
	return 1;
}

static void uncrypt(Pdf *p, int how, int num, int gen, const uint8_t *in, size_t n, uint8_t *out, size_t *m);

static Obj str_made(Pdf *p, const void *s, size_t n)
{
	Obj o = {.t = P_STR, .n = (int)n};
	o.s = room(p, n + 1);
	if (n)
		memcpy(o.s, s, n);
	o.s[n] = 0;
	return o;
}

static Obj parse(Lex *l, int deep);

static Obj parse_string(Lex *l)
{
	Out t = {0};
	int depth = 1;
	put(&t, "", 0);
	if (l->b[l->at] == '<') {
		int half = -1, v;
		for (l->at++; l->at < l->n && l->b[l->at] != '>'; l->at++)
			if ((v = hexval(l->b[l->at])) >= 0) {
				uint8_t c = (uint8_t)(half < 0 ? 0 : half << 4 | v);
				if (half < 0)
					half = v;
				else
					put(&t, &c, 1), half = -1;
			}
		if (half >= 0) {
			uint8_t c = (uint8_t)(half << 4);
			put(&t, &c, 1);
		}
		l->at += l->at < l->n;
	} else
		for (l->at++; l->at < l->n; l->at++) {
			uint8_t c = l->b[l->at];
			if (c == ')' && !--depth) {
				l->at++;
				break;
			}
			if (c == '(')
				depth++;
			if (c == '\\' && l->at + 1 < l->n) {
				c = l->b[++l->at];
				if (c >= '0' && c <= '7') {
					int v = c - '0';
					for (int k = 0; k < 2 && l->at + 1 < l->n && l->b[l->at + 1] >= '0' && l->b[l->at + 1] <= '7'; k++)
						v = v * 8 + l->b[++l->at] - '0';
					c = (uint8_t)v;
				} else if (c == 13 || c == 10) {
					if (c == 13 && l->at + 1 < l->n && l->b[l->at + 1] == 10)
						l->at++;
					continue;
				} else
					c = c == 'n' ? 10 : c == 'r' ? 13 : c == 't' ? 9 : c == 'b' ? 8 : c == 'f' ? 12 : c;
			}
			put(&t, &c, 1);
		}
	if (t.n > 1 << 30)
		t.n = 0;
	Obj o;
	if (l->num && l->p->on && l->p->strings) {
		uint8_t *d = grown(NULL, t.n + 16);
		size_t m;
		uncrypt(l->p, l->p->strings, l->num, l->gen, t.p, t.n, d, &m);
		o = str_made(l->p, d, m);
		free(d);
	} else
		o = str_made(l->p, t.p, t.n);
	free(t.p);
	return o;
}

static Obj parse_name(Lex *l)
{
	size_t i = ++l->at, k = 0;
	while (i < l->n && !space(l->b[i]) && !mark_(l->b[i]))
		i++;
	Obj o = {.t = P_NAME};
	o.s = room(l->p, i - l->at + 1);
	for (size_t j = l->at; j < i; j++)
		if (l->b[j] == '#' && j + 2 < i && hexval(l->b[j + 1]) >= 0 && hexval(l->b[j + 2]) >= 0)
			o.s[k++] = (char)(hexval(l->b[j + 1]) << 4 | hexval(l->b[j + 2])), j += 2;
		else
			o.s[k++] = (char)l->b[j];
	o.s[k] = 0, o.n = (int)k, l->at = i;
	return o;
}

static Obj parse_number(Lex *l)
{
	size_t i = l->at;
	int neg = 0, real = 0;
	double v = 0, k = 1;
	while (i < l->n && (l->b[i] == '+' || l->b[i] == '-'))
		neg |= l->b[i++] == '-';
	for (; i < l->n && (isdigit(l->b[i]) || l->b[i] == '.' || l->b[i] == '-'); i++)
		if (l->b[i] == '.')
			real = 1;
		else if (l->b[i] == '-')   /* ("12.-34": what some write; the rest isn't looked at) */
			while (i + 1 < l->n && (isdigit(l->b[i + 1]) || l->b[i + 1] == '.'))
				i++;
		else if (real)
			v += (l->b[i] - '0') * (k /= 10);
		else
			v = v * 10 + l->b[i] - '0';
	l->at = i > l->at ? i : l->at + 1;
	v = neg ? -v : v;
	return real || fabs(v) > 9e15 ? (Obj){.t = P_REAL, .r = v} : (Obj){.t = P_INT, .i = (long long)v};
}

static void pushed(Pdf *p, Obj *a, Obj v)
{
	if (a->n == a->cap) {
		int cap = a->cap ? a->cap * 2 : 8;
		Obj *t = room(p, (size_t)cap * sizeof *t);
		if (a->n)
			memcpy(t, a->v, (size_t)a->n * sizeof *t);
		a->v = t, a->cap = cap;
	}
	a->v[a->n++] = v;
}

static Obj parse(Lex *l, int deep)
{
	Obj o = {0};
	skip(l);
	if (l->at >= l->n || deep > DEEP)
		return o;
	int c = l->b[l->at];
	if (c == '/')
		return parse_name(l);
	if (c == '(' || (c == '<' && (l->at + 1 >= l->n || l->b[l->at + 1] != '<')))
		return parse_string(l);
	if (c == '[' || c == '<') {
		int dict = c == '<';
		l->at += 1 + dict, o.t = dict ? P_DICT : P_ARR;
		for (;;) {
			skip(l);
			if (l->at >= l->n)
				break;
			if (l->b[l->at] == ']' || l->b[l->at] == '>') {
				int two = l->b[l->at] == '>' && l->at + 1 < l->n && l->b[l->at + 1] == '>';
				if (dict && l->b[l->at] == ']') {   /* (a stray one) */
					l->at++;
					continue;
				}
				l->at += 1 + two;
				break;
			}
			if (dict) {
				if (l->b[l->at] != '/') {
					size_t was = l->at;
					if (word(l, "endobj") || word(l, "stream")) {   /* (never closed) */
						l->at = was;
						break;
					}
					(void)parse(l, deep + 1);
					if (l->at == was)
						l->at++;
					continue;
				}
				Obj k = parse_name(l);
				skip(l);
				Obj v = l->at < l->n && l->b[l->at] == '>' ? (Obj){0} : parse(l, deep + 1);
				pushed(l->p, &o, k), pushed(l->p, &o, v);
			} else {
				size_t was = l->at;
				if (word(l, "endobj")) {
					l->at = was;
					break;
				}
				Obj v = parse(l, deep + 1);
				if (l->at == was)
					l->at++;
				else
					pushed(l->p, &o, v);
			}
		}
		if (dict)
			o.n /= 2;
		return o;
	}
	if (isdigit(c) || c == '+' || c == '-' || c == '.') {
		size_t was = l->at;
		long long a, b;
		if (isdigit(c) && whole(l, &a) && whole(l, &b) && word(l, "R") && a < MOST && b < 65536)
			return (Obj){.t = P_REF, .ref = {(int)a, (int)b}};
		l->at = was;
		return parse_number(l);
	}
	if (word(l, "true"))
		return (Obj){.t = P_BOOL, .i = 1};
	if (word(l, "false"))
		return (Obj){.t = P_BOOL};
	if (word(l, "null"))
		return o;
	size_t was = l->at;
	while (l->at < l->n && !space(l->b[l->at]) && !mark_(l->b[l->at]))
		l->at++;
	if (l->at == was && (c == ')' || c == '{' || c == '}'))
		l->at++;
	return o;
}
/* (a dictionary's n counts pairs, its room things) */

static const uint8_t *found(const uint8_t *b, size_t n, const char *w)
{
	return n ? memmem(b, n, w, strlen(w)) : NULL;
}

/* "12 0 obj" and what it is, there; 0: it isn't one */
static int parse_at(Pdf *p, size_t off, int want, Obj *out, int plain, size_t *end)
{
	Lex l = {p, p->buf, p->n, off, 0, 0};
	long long num, gen;
	if (off >= p->n || !whole(&l, &num) || !whole(&l, &gen) || !word(&l, "obj") || num < 0 || num >= MOST || (want >= 0 && num != want))
		return 0;
	if (!plain && num != p->cryptobj)
		l.num = (int)num, l.gen = (int)gen;
	Obj o = parse(&l, 0);
	if (o.t == P_DICT) {
		size_t was = l.at;
		if (word(&l, "stream")) {
			if (l.at < l.n && l.b[l.at] == 13)
				l.at++;
			if (l.at < l.n && l.b[l.at] == 10)
				l.at++;
			Obj *k = plain == 2 ? NULL : pdf_at(p, &o, "Length");
			for (int i = 0; plain == 2 && i < o.n; i++)
				if (!strcmp(o.v[2 * i].s, "Length") && o.v[2 * i + 1].t == P_INT)
					k = &o.v[2 * i + 1];
			size_t len = k && k->t == P_INT && k->i >= 0 && (unsigned long long)k->i <= l.n - l.at ? (size_t)k->i : (size_t)-1;
			Lex e = {p, p->buf, p->n, len == (size_t)-1 ? 0 : l.at + len, 0, 0};
			if (len == (size_t)-1 || !word(&e, "endstream")) {   /* (its length is wrong: to the word that ends it) */
				const uint8_t *z = found(l.b + l.at, l.n - l.at, "endstream");
				len = z ? (size_t)(z - (l.b + l.at)) : l.n - l.at;
				if (z && len && l.b[l.at + len - 1] == 10)
					len--;
				if (z && len && l.b[l.at + len - 1] == 13)
					len--;
			}
			o.t = P_STREAM, o.data = l.b + l.at, o.len = len, o.num = (int)num, o.gen = (int)gen;
			l.at += len;
		} else
			l.at = was;
	}
	*out = o;
	if (end)
		*end = l.at;
	return (int)num + 1;
}

/* ---------- encrypted ---------- */

static const uint8_t pad_[32] = {0x28, 0xBF, 0x4E, 0x5E, 0x4E, 0x75, 0x8A, 0x41, 0x64, 0x00, 0x4E, 0x56, 0xFF, 0xFA, 0x01, 0x08, 0x2E, 0x2E, 0x00, 0xB6, 0xD0, 0x68, 0x3E, 0x80, 0x2F, 0x0C, 0xA9, 0xFE, 0x64, 0x53, 0x69, 0x7A};

static int object_key(Pdf *p, int how, int num, int gen, uint8_t k[32])
{
	if (how == CR_AES256) {
		memcpy(k, p->key, 32);
		return 32;
	}
	uint8_t t[32 + 9], h[64];
	int n = p->nkey;
	memcpy(t, p->key, (size_t)n);
	t[n++] = (uint8_t)num, t[n++] = (uint8_t)(num >> 8), t[n++] = (uint8_t)(num >> 16), t[n++] = (uint8_t)gen, t[n++] = (uint8_t)(gen >> 8);
	if (how == CR_AES)
		memcpy(t + n, "sAlT", 4), n += 4;
	hash_of(HASH_MD5, t, (size_t)n, h);
	n = p->nkey + 5 > 16 ? 16 : p->nkey + 5;
	memset(k, 0, 32), memcpy(k, h, (size_t)n);
	return n;
}

static void uncrypt(Pdf *p, int how, int num, int gen, const uint8_t *in, size_t n, uint8_t *out, size_t *m)   /* (out: n + 16 of room) */
{
	uint8_t k[32];
	int nk = object_key(p, how, num, gen, k);
	*m = 0;
	if (how == CR_RC4)
		rc4(k, nk, in, out, n), *m = n;
	else if (n >= 32 || (n >= 16 && n % 16 == 0)) {
		size_t b = (n - 16) & ~(size_t)15;
		if (b && aes_cbc(0, k, nk, in, in + 16, out, b) == 0)
			*m = out[b - 1] >= 1 && out[b - 1] <= 16 ? b - out[b - 1] : b;
	}
}

static void encrypt(Pdf *p, int how, int num, int gen, const uint8_t *in, size_t n, Out *o)
{
	uint8_t k[32], *t = grown(NULL, n + 48);
	int nk = object_key(p, how, num, gen, k);
	if (how == CR_RC4)
		rc4(k, nk, in, t, n), put(o, t, n);
	else {
		size_t b = (n / 16 + 1) * 16;
		uint8_t *q = grown(NULL, b);
		if (n)
			memcpy(q, in, n);
		memset(q + n, (int)(b - n), b - n);
		if (getrandom(t, 16, 0) != 16)
			memset(t, 0x5a, 16);
		aes_cbc(1, k, nk, t, q, t + 16, b);
		put(o, t, b + 16);
		free(q);
	}
	free(t);
}

static int hash_r6(const uint8_t *pw, size_t n, const uint8_t *salt, const uint8_t *u, uint8_t out[32])   /* (what version 6's passwords go through) */
{
	uint8_t k[64], *t = grown(NULL, 64 * (127 + 64 + 48)), *e = grown(NULL, 64 * (127 + 64 + 48));
	memcpy(t, pw, n), memcpy(t + n, salt, 8);
	if (u)
		memcpy(t + n + 8, u, 48);
	int len = hash_of(HASH_SHA256, t, n + 8 + (u ? 48 : 0), k), ok = len == 32;
	for (int i = 0; ok; i++) {
		size_t one = n + (size_t)len + (u ? 48 : 0);
		memcpy(t, pw, n), memcpy(t + n, k, (size_t)len);
		if (u)
			memcpy(t + n + len, u, 48);
		for (int j = 1; j < 64; j++)
			memcpy(t + one * (size_t)j, t, one);
		if (aes_cbc(1, k, 16, k + 16, t, e, one * 64))
			ok = 0;
		int s = 0;
		for (int j = 0; j < 16; j++)
			s += e[j];
		s %= 3;
		len = hash_of(s == 0 ? HASH_SHA256 : s == 1 ? HASH_SHA384 : HASH_SHA512, e, one * 64, k);
		if (!len)
			ok = 0;
		if (i >= 63 && e[one * 64 - 1] <= i - 31)
			break;
	}
	memcpy(out, k, 32);
	free(t), free(e);
	return ok;
}

static void old_key(Pdf *p, const uint8_t pw[32], const Obj *O, const Obj *id, uint8_t key[32])
{
	Out t = {0};
	uint8_t h[64];
	uint32_t P = (uint32_t)p->perms;
	uint8_t q[4] = {(uint8_t)P, (uint8_t)(P >> 8), (uint8_t)(P >> 16), (uint8_t)(P >> 24)};
	put(&t, pw, 32), put(&t, O->s, 32), put(&t, q, 4);
	if (id && id->t == P_STR)
		put(&t, id->s, (size_t)id->n);
	if (p->rev >= 4 && !p->meta)
		put(&t, "\xff\xff\xff\xff", 4);
	hash_of(HASH_MD5, t.p, t.n, h);
	for (int i = 0; p->rev >= 3 && i < 50; i++)
		hash_of(HASH_MD5, h, (size_t)p->nkey, h);
	memset(key, 0, 32), memcpy(key, h, (size_t)p->nkey);
	free(t.p);
}

static int old_fits(Pdf *p, const uint8_t key[32], const Obj *U, const Obj *id)
{
	uint8_t t[64], x[32], k[32];
	if (p->rev < 3) {
		rc4(key, p->nkey, pad_, t, 32);
		return !memcmp(t, U->s, 32);
	}
	Out o = {0};
	put(&o, pad_, 32);
	if (id && id->t == P_STR)
		put(&o, id->s, (size_t)id->n);
	hash_of(HASH_MD5, o.p, o.n, t);
	free(o.p);
	for (int i = 0; i < 20; i++) {
		for (int j = 0; j < p->nkey; j++)
			k[j] = key[j] ^ (uint8_t)i;
		rc4(k, p->nkey, t, x, 16), memcpy(t, x, 16);
	}
	return !memcmp(t, U->s, 16);
}

static int unlock(Pdf *p, const char *password)   /* PDF_OK, _PASSWORD or _LOCKED */
{
	Obj *e = pdf_at(p, &p->trailer, "Encrypt");
	p->on = 0;
	if (e->t != P_DICT)
		return PDF_OK;
	Obj *raw = pdf_raw(p, &p->trailer, "Encrypt");
	p->cryptobj = raw && raw->t == P_REF ? raw->ref.num : 0;
	int V = pdf_int(pdf_at(p, e, "V"), 0), R = pdf_int(pdf_at(p, e, "R"), 0);
	Obj *O = pdf_at(p, e, "O"), *U = pdf_at(p, e, "U"), *id = pdf_nth(p, pdf_at(p, &p->trailer, "ID"), 0), *m = pdf_at(p, e, "EncryptMetadata");
	uint8_t h[64];
	if (!pdf_name_is(pdf_at(p, e, "Filter"), "Standard") || O->t != P_STR || U->t != P_STR || O->n < 32 || U->n < 32 || !hash_of(HASH_MD5, "", 0, h))
		return PDF_LOCKED;
	p->rev = R, p->perms = pdf_int(pdf_at(p, e, "P"), -1), p->meta = !(m->t == P_BOOL && !m->i);
	p->nkey = V == 1 ? 5 : pdf_int(pdf_at(p, e, "Length"), 40) / 8;
	p->nkey = p->nkey < 5 ? 5 : p->nkey > 16 ? 16 : p->nkey;
	if (V == 1 || V == 2 || V == 3)
		p->streams = p->strings = CR_RC4;
	else if (V == 4 || V == 5) {
		Obj *cf = pdf_at(p, e, "CF");
		for (int i = 0; i < 2; i++) {
			Obj *n = pdf_at(p, e, i ? "StrF" : "StmF"), *f = n->t == P_NAME ? pdf_at(p, pdf_at(p, cf, n->s), "CFM") : n;
			int how = pdf_name_is(f, "V2") ? CR_RC4 : pdf_name_is(f, "AESV2") ? CR_AES : pdf_name_is(f, "AESV3") ? CR_AES256 : CR_NONE;
			*(i ? &p->strings : &p->streams) = how;
		}
		p->nkey = V == 4 ? 16 : 32;
	} else
		return PDF_LOCKED;
	size_t n = strlen(password);
	p->owner = 0;
	if (V == 5) {
		Obj *OE = pdf_at(p, e, "OE"), *UE = pdf_at(p, e, "UE");
		const uint8_t *u = (const uint8_t *)U->s, *o = (const uint8_t *)O->s;
		uint8_t t[256];
		n = n > 127 ? 127 : n;
		if (O->n < 48 || U->n < 48 || OE->t != P_STR || UE->t != P_STR || OE->n < 32 || UE->n < 32)
			return PDF_LOCKED;
		for (int own = 1; own >= 0; own--) {
			const uint8_t *of = own ? o : u;
			for (int step = 0; step < 2; step++) {
				if (R >= 6) {
					if (!hash_r6((const uint8_t *)password, n, of + 32 + 8 * step, own ? u : NULL, h))
						return PDF_LOCKED;
				} else {
					memcpy(t, password, n), memcpy(t + n, of + 32 + 8 * step, 8), memcpy(t + n + 8, u, 48);
					hash_of(HASH_SHA256, t, n + 8 + (own ? 48 : 0), h);
				}
				if (!step && memcmp(h, of, 32))
					break;
				if (step) {
					static const uint8_t zero[16];
					aes_cbc(0, h, 32, zero, (const uint8_t *)(own ? OE : UE)->s, p->key, 32);
					p->on = 1, p->owner = own;
					return PDF_OK;
				}
			}
		}
		return PDF_PASSWORD;
	}
	uint8_t pw[32], key[32];
	for (int own = 0; own < 2; own++) {   /* (as whoever opens it; then as its owner, whose password has the other's in it) */
		memcpy(pw, password, n < 32 ? n : 32);
		if (n < 32)
			memcpy(pw + n, pad_, 32 - n);
		if (own) {
			uint8_t t[32], x[32], k[32];
			hash_of(HASH_MD5, pw, 32, h);
			for (int i = 0; R >= 3 && i < 50; i++)
				hash_of(HASH_MD5, h, 16, h);
			memcpy(t, O->s, 32);
			for (int i = R >= 3 ? 19 : 0; i >= 0; i--) {
				for (int j = 0; j < p->nkey; j++)
					k[j] = h[j] ^ (uint8_t)i;
				rc4(k, p->nkey, t, x, 32), memcpy(t, x, 32);
			}
			memcpy(pw, t, 32);
		}
		old_key(p, pw, O, id, key);
		if (old_fits(p, key, U, id)) {
			memcpy(p->key, key, 32), p->on = 1, p->owner = own;
			return PDF_OK;
		}
	}
	return PDF_PASSWORD;
}

/* ---------- unpacked ---------- */

static uint8_t *inflated(const uint8_t *in, size_t n, size_t *m)
{
	z_stream z = {0};
	Out o = {0};
	uint8_t t[32768];
	if (inflateInit(&z) != Z_OK)
		return NULL;
	int r = Z_OK;
	z.next_in = (Bytef *)(uintptr_t)in;
	size_t left = n;
	while (r == Z_OK && o.n < UNPACK_MAX) {
		if (!z.avail_in && left)
			z.avail_in = left > 1u << 30 ? 1u << 30 : (uInt)left, left -= z.avail_in;
		z.next_out = t, z.avail_out = sizeof t;
		r = inflate(&z, Z_NO_FLUSH);
		put(&o, t, sizeof t - z.avail_out);
		if (r == Z_OK && !z.avail_in && !left && z.avail_out)
			break;
	}
	inflateEnd(&z);
	put(&o, "", 0);
	*m = o.n;
	return o.p;   /* (what there was of it, when it's broken) */
}

static uint8_t *unlzw(const uint8_t *in, size_t n, int early, size_t *m)
{
	struct { int prev; uint8_t c, first; int len; } *t = grown(NULL, 4097 * sizeof *t);
	Out o = {0};
	int bits = 9, next = 258, prev = -1, nb = 0;
	uint32_t acc = 0;
	put(&o, "", 0);
	for (int i = 0; i < 256; i++)
		t[i].prev = -1, t[i].c = t[i].first = (uint8_t)i, t[i].len = 1;
	for (size_t i = 0; o.n < UNPACK_MAX;) {
		while (nb < bits && i < n)
			acc = acc << 8 | in[i++], nb += 8;
		if (nb < bits)
			break;
		int c = (int)(acc >> (nb - bits)) & ((1 << bits) - 1);
		nb -= bits;
		if (c == 257)
			break;
		if (c == 256) {
			bits = 9, next = 258, prev = -1;
			continue;
		}
		if (c > next || (c == next && prev < 0) || (c > 255 && c < 258))
			break;
		int s = c < next ? c : prev, len = t[s].len;
		uint8_t first = t[s].first;
		if (o.n + (size_t)len + 2 > o.cap)
			o.p = grown(o.p, o.cap = (o.n + (size_t)len + 2) * 2);
		for (int k = len - 1, q = s; k >= 0; k--, q = t[q].prev)
			o.p[o.n + (size_t)k] = t[q].c;
		o.n += (size_t)len;
		if (c == next)
			o.p[o.n++] = first;
		if (prev >= 0 && next < 4096)
			t[next].prev = prev, t[next].c = first, t[next].first = t[prev].first, t[next].len = t[prev].len + 1, next++;
		prev = c;
		bits = next + early >= 2048 ? 12 : next + early >= 1024 ? 11 : next + early >= 512 ? 10 : 9;
	}
	free(t);
	*m = o.n;
	return o.p;
}

static uint8_t *un85(const uint8_t *in, size_t n, size_t *m)
{
	Out o = {0};
	uint32_t v = 0;
	int k = 0;
	put(&o, "", 0);
	for (size_t i = 0; i < n && in[i] != '~'; i++) {
		if (in[i] == 'z' && !k) {
			put(&o, "\0\0\0\0", 4);
			continue;
		}
		if (in[i] < '!' || in[i] > 'u')
			continue;
		v = v * 85 + in[i] - '!';
		if (++k == 5) {
			uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
			put(&o, b, 4), k = 0, v = 0;
		}
	}
	if (k > 1) {
		for (int j = k; j < 5; j++)
			v = v * 85 + 84;
		uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
		put(&o, b, (size_t)k - 1);
	}
	*m = o.n;
	return o.p;
}

static uint8_t *unhex(const uint8_t *in, size_t n, size_t *m)
{
	Out o = {0};
	int half = -1, v;
	put(&o, "", 0);
	for (size_t i = 0; i < n && in[i] != '>'; i++)
		if ((v = hexval(in[i])) >= 0) {
			uint8_t c = (uint8_t)((half < 0 ? 0 : half) << 4 | v);
			if (half < 0)
				half = v;
			else
				put(&o, &c, 1), half = -1;
		}
	*m = o.n;
	return o.p;
}

static uint8_t *unrun(const uint8_t *in, size_t n, size_t *m)
{
	Out o = {0};
	put(&o, "", 0);
	for (size_t i = 0; i < n && in[i] != 128 && o.n < UNPACK_MAX;) {
		size_t k = in[i++];
		if (k < 128) {
			k = k + 1 > n - i ? n - i : k + 1;
			put(&o, in + i, k), i += k;
		} else if (i < n) {
			uint8_t t[128];
			memset(t, in[i++], 257 - k), put(&o, t, 257 - k);
		}
	}
	*m = o.n;
	return o.p;
}

static int unpredicted(Pdf *p, Obj *parms, uint8_t *d, size_t *n)
{
	int how = pdf_int(pdf_at(p, parms, "Predictor"), 1), colors = pdf_int(pdf_at(p, parms, "Colors"), 1), bpc = pdf_int(pdf_at(p, parms, "BitsPerComponent"), 8), cols = pdf_int(pdf_at(p, parms, "Columns"), 1);
	if (how <= 1)
		return 1;
	if (colors < 1 || colors > 32 || bpc < 1 || bpc > 16 || cols < 1 || cols > 1 << 24)
		return 0;
	size_t bpp = ((size_t)(colors * bpc) + 7) / 8, row = ((size_t)colors * (size_t)bpc * (size_t)cols + 7) / 8, m = 0;
	if (how == 2) {
		if (bpc != 8)
			return 0;
		for (size_t y = 0; y + row <= *n; y += row)
			for (size_t x = bpp; x < row; x++)
				d[y + x] = (uint8_t)(d[y + x] + d[y + x - bpp]);
		return 1;
	}
	uint8_t *up = calloc(1, row + 1);
	if (!up)
		return 0;
	for (size_t y = 0; y < *n; y += row + 1) {
		size_t k = *n - y - 1 < row ? *n - y - 1 : row;
		int f = d[y];
		uint8_t *q = d + y + 1;
		for (size_t x = 0; x < k; x++) {
			int a = x >= bpp ? q[x - bpp] : 0, b = up[x], c = x >= bpp ? up[x - bpp] : 0, v = 0;
			if (f == 1)
				v = a;
			else if (f == 2)
				v = b;
			else if (f == 3)
				v = (a + b) / 2;
			else if (f == 4) {
				int t = a + b - c, pa = abs(t - a), pb = abs(t - b), pc = abs(t - c);
				v = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
			}
			q[x] = (uint8_t)(q[x] + v);
		}
		memcpy(up, q, k), memmove(d + m, q, k), m += k;
	}
	free(up);
	*n = m;
	return 1;
}

static int stream_crypt(Pdf *p, Obj *o)   /* (how the file has it: 0 not at all) */
{
	if (!p->on || o->own || pdf_name_is(pdf_at(p, o, "Type"), "XRef"))
		return 0;
	if (!p->meta && pdf_name_is(pdf_at(p, o, "Type"), "Metadata"))
		return 0;
	Obj *f = pdf_at(p, o, "Filter");
	if (pdf_name_is(f->t == P_ARR ? pdf_nth(p, f, 0) : f, "Crypt"))
		return 0;
	return p->streams;
}

static uint8_t *stored(Pdf *p, Obj *o, size_t *n)   /* (a stream's bytes, not encrypted but packed still) */
{
	int how = stream_crypt(p, o);
	uint8_t *d = grown(NULL, o->len + 17);
	*n = o->len;
	if (how)
		uncrypt(p, how, o->num, o->gen, o->data, o->len, d, n);
	else if (o->len)
		memcpy(d, o->data, o->len);
	d[*n] = 0;
	return d;
}

uint8_t *pdf_unpacked(Pdf *p, Obj *o, size_t *n)
{
	o = pdf_is(p, o);
	if (o->t != P_STREAM)
		return NULL;
	uint8_t *d = stored(p, o, n);
	Obj *f = pdf_at(p, o, "Filter"), *a = pdf_at(p, o, "DecodeParms");
	int k = f->t == P_ARR ? f->n : f->t == P_NAME;
	for (int i = 0; d && i < k && i < 16; i++) {
		Obj *g = f->t == P_ARR ? pdf_nth(p, f, i) : f, *q = a->t == P_ARR ? pdf_nth(p, a, i) : a;
		uint8_t *t = NULL;
		size_t m = 0;
		if (pdf_name_is(g, "FlateDecode") || pdf_name_is(g, "Fl"))
			t = inflated(d, *n, &m);
		else if (pdf_name_is(g, "LZWDecode") || pdf_name_is(g, "LZW"))
			t = unlzw(d, *n, pdf_int(pdf_at(p, q, "EarlyChange"), 1) != 0, &m);
		else if (pdf_name_is(g, "ASCII85Decode") || pdf_name_is(g, "A85"))
			t = un85(d, *n, &m);
		else if (pdf_name_is(g, "ASCIIHexDecode") || pdf_name_is(g, "AHx"))
			t = unhex(d, *n, &m);
		else if (pdf_name_is(g, "RunLengthDecode") || pdf_name_is(g, "RL"))
			t = unrun(d, *n, &m);
		else if (pdf_name_is(g, "Crypt"))
			continue;
		free(d), d = t, *n = m;
		if (d && (pdf_name_is(g, "FlateDecode") || pdf_name_is(g, "Fl") || pdf_name_is(g, "LZWDecode") || pdf_name_is(g, "LZW")) && !unpredicted(p, q, d, n))
			free(d), d = NULL;
	}
	return d;
}

/* ---------- where everything is ---------- */

static void entries(Pdf *p, int n)
{
	if (n <= p->nx)
		return;
	if (n > p->cx)
		p->x = grown(p->x, (size_t)(p->cx = n + n / 2 + 64) * sizeof *p->x);
	memset(p->x + p->nx, 0, (size_t)(n - p->nx) * sizeof *p->x);
	p->nx = n;
}

static void entry(Pdf *p, long long i, Entry e, int over)
{
	if (i < 0 || i >= MOST)
		return;
	entries(p, (int)i + 1);
	if (over || !p->x[i].kind)
		p->x[i] = e;
}

static void trailer_from(Pdf *p, const Obj *d)   /* (what a newer one said stays) */
{
	for (int i = 0; i < d->n; i++)
		if (!pdf_raw(p, &p->trailer, d->v[2 * i].s))
			pdf_set(p, &p->trailer, d->v[2 * i].s, d->v[2 * i + 1]);
}

static int read_table(Pdf *p, size_t off, long long *prev, long long *also)
{
	Lex l = {p, p->buf, p->n, off, 0, 0};
	*prev = *also = -1;
	if (word(&l, "xref")) {
		long long a, n;
		while (whole(&l, &a) && whole(&l, &n)) {
			for (long long i = 0; i < n; i++) {
				long long o, g;
				if (!whole(&l, &o) || !whole(&l, &g))
					return 0;
				if (word(&l, "n"))
					entry(p, a + i, (Entry){1, (int)g, (size_t)o + p->base}, 0);
				else if (word(&l, "f"))
					entry(p, a + i, (Entry){3, 0, 0}, 0);
				else
					return 0;
			}
		}
		if (!word(&l, "trailer"))
			return 0;
		Obj d = parse(&l, 0);
		if (d.t != P_DICT)
			return 0;
		*prev = pdf_int(pdf_at(p, &d, "Prev"), -1), *also = pdf_int(pdf_at(p, &d, "XRefStm"), -1);
		trailer_from(p, &d);
		return 1;
	}
	Obj o;
	if (!parse_at(p, off, -1, &o, 1, NULL) || o.t != P_STREAM || !pdf_name_is(pdf_at(p, &o, "Type"), "XRef"))
		return 0;
	size_t n;
	uint8_t *d = pdf_unpacked(p, &o, &n);
	Obj *w = pdf_at(p, &o, "W"), *ix = pdf_at(p, &o, "Index");
	int f[3], row = 0;
	for (int i = 0; i < 3; i++)
		f[i] = pdf_int(pdf_nth(p, w, i), 0), f[i] = f[i] < 0 || f[i] > 8 ? 0 : f[i], row += f[i];
	size_t at = 0;
	for (int s = 0; d && row && s < (ix->t == P_ARR ? ix->n / 2 : 1); s++) {
		long long a = ix->t == P_ARR ? pdf_int(pdf_nth(p, ix, 2 * s), 0) : 0, k = ix->t == P_ARR ? pdf_int(pdf_nth(p, ix, 2 * s + 1), 0) : pdf_int(pdf_at(p, &o, "Size"), 0);
		for (long long i = 0; i < k && at + (size_t)row <= n; i++) {
			unsigned long long v[3] = {f[0] ? 0 : 1, 0, 0};
			for (int j = 0; j < 3; j++)
				for (int b = 0; b < f[j]; b++)
					v[j] = v[j] << 8 | d[at++];
			if (v[0] == 1)
				entry(p, a + i, (Entry){1, (int)(v[2] & 0xffff), (size_t)v[1] + p->base}, 0);
			else if (v[0] == 2)
				entry(p, a + i, (Entry){2, (int)(v[2] & 0x7fffffff), (size_t)v[1]}, 0);
			else if (!v[0])
				entry(p, a + i, (Entry){3, 0, 0}, 0);
		}
	}
	free(d);
	*prev = pdf_int(pdf_at(p, &o, "Prev"), -1);
	o.t = P_DICT;
	trailer_from(p, &o);
	return 1;
}

static int read_tables(Pdf *p)
{
	size_t from = p->n > 2048 ? p->n - 2048 : 0;
	const uint8_t *s = NULL, *t = p->buf + from;
	while ((t = found(t, p->n - (size_t)(t - p->buf), "startxref")))
		s = t, t += 9;
	if (!s)
		return 0;
	Lex l = {p, p->buf, p->n, (size_t)(s - p->buf) + 9, 0, 0};
	long long at, prev, also;
	if (!whole(&l, &at))
		return 0;
	const uint8_t *h = found(p->buf, p->n < 4096 ? p->n : 4096, "%PDF-");
	size_t head = h ? (size_t)(h - p->buf) : 0;
	for (int i = 0; i < 2; i++) {
		p->base = i ? head : 0;
		Lex q = {p, p->buf, p->n, (size_t)at + p->base, 0, 0};
		long long a, b;
		if (q.at < p->n && (p->table = word(&q, "xref") != 0))
			break;
		if (q.at < p->n && whole(&q, &a) && whole(&q, &b) && word(&q, "obj"))
			break;
		if (i || !head)
			return 0;
	}
	p->last = (size_t)at;
	for (int i = 0; at >= 0 && i < 4096; i++) {
		if ((size_t)at + p->base >= p->n || !read_table(p, (size_t)at + p->base, &prev, &also))
			return 0;
		if (also >= 0) {
			long long a, b;
			(void)((size_t)also + p->base < p->n && read_table(p, (size_t)also + p->base, &a, &b));
		}
		if (prev == at)
			break;
		at = prev;
	}
	return 1;
}

static void in_stream(Pdf *p, int num, int over)   /* (what an object stream has in it: noted) */
{
	Obj *o = pdf_obj(p, num);
	size_t n;
	uint8_t *d = pdf_unpacked(p, o, &n);
	int k = pdf_int(pdf_at(p, o, "N"), 0);
	Lex l = {p, d, n, 0, 0, 0};
	long long a, b;
	for (int i = 0; d && i < k && whole(&l, &a) && whole(&l, &b); i++)
		if (a < MOST && (a >= p->nx || p->x[a].kind != 1 || over))
			entry(p, a, (Entry){2, i, (size_t)num}, 1);
	free(d);
}

static void rebuild(Pdf *p)   /* (its tables are no good: every object looked for) */
{
	p->nx = 0, p->trailer = pdf_mdict(), p->base = 0, p->rebuilt = 1, p->table = 1;
	int *str = NULL, nstr = 0;
	for (size_t i = 0; i + 5 < p->n; i++) {
		if (p->buf[i] == 't' && !memcmp(p->buf + i, "trailer", i + 7 <= p->n ? 7 : 1)) {
			Lex l = {p, p->buf, p->n, i + 7, 0, 0};
			Obj d = parse(&l, 0);
			if (d.t == P_DICT)
				for (int k = 0; k < d.n; k++)   /* (the last one's word goes) */
					pdf_set(p, &p->trailer, d.v[2 * k].s, d.v[2 * k + 1]);
			i += 6;
			continue;
		}
		if (p->buf[i] != 'o' || p->buf[i + 1] != 'b' || p->buf[i + 2] != 'j' || !i || (p->buf[i - 1] != ' ' && !space(p->buf[i - 1])))
			continue;
		size_t k = i;   /* (back over the two numbers) */
		while (k && space(p->buf[k - 1])) k--;
		size_t e = k;
		while (k && isdigit(p->buf[k - 1])) k--;
		if (k == e) continue;
		size_t sp = k;
		while (k && space(p->buf[k - 1])) k--;
		if (k == sp) continue;
		e = k;
		while (k && isdigit(p->buf[k - 1])) k--;
		if (k == e) continue;
		Lex l = {p, p->buf, p->n, k, 0, 0};
		long long num, gen;
		if (!whole(&l, &num) || !whole(&l, &gen) || num >= MOST)
			continue;
		entry(p, num, (Entry){1, (int)gen, k}, 1);
		Obj o;
		size_t end;
		if (parse_at(p, k, -1, &o, 2, &end) && o.t == P_STREAM) {
			for (int j = 0; j < o.n; j++) {
				if (!strcmp(o.v[2 * j].s, "Type") && pdf_name_is(&o.v[2 * j + 1], "XRef"))
					for (int q = 0; q < o.n; q++) {
						const char *key = o.v[2 * q].s;
						if (!strcmp(key, "Root") || !strcmp(key, "Info") || !strcmp(key, "ID") || !strcmp(key, "Encrypt"))
							pdf_set(p, &p->trailer, key, o.v[2 * q + 1]);
					}
				if (!strcmp(o.v[2 * j].s, "Type") && pdf_name_is(&o.v[2 * j + 1], "ObjStm"))
					str = grown(str, (size_t)(nstr + 1) * sizeof *str), str[nstr++] = (int)num;
			}
			i = end > i ? end - 1 : i;
		}
	}
	p->nobj = 0;   /* (what's been looked at so far was before all this) */
	if (unlock(p, p->password) == PDF_OK)
		for (int i = 0; i < nstr; i++)
			in_stream(p, str[i], 0);
	free(str);
	pdf_unset(&p->trailer, "Prev"), pdf_unset(&p->trailer, "XRefStm");
	if (pdf_at(p, &p->trailer, "Root")->t != P_DICT)
		for (int i = 0; i < p->nx; i++)
			if (pdf_name_is(pdf_at(p, pdf_obj(p, i), "Type"), "Catalog"))
				pdf_set(p, &p->trailer, "Root", pdf_mref(i));
}

/* ---------- got at ---------- */

static Obj nothing;

Obj *pdf_obj(Pdf *p, int num)
{
	if (num <= 0 || num >= p->nx) {
		memset(&nothing, 0, sizeof nothing);
		return &nothing;
	}
	if (p->nobj < p->nx) {
		p->obj = grown(p->obj, (size_t)p->nx * sizeof *p->obj), p->dirty = grown(p->dirty, (size_t)p->nx), p->busy = grown(p->busy, (size_t)p->nx);
		memset(p->obj + p->nobj, 0, (size_t)(p->nx - p->nobj) * sizeof *p->obj);
		memset(p->dirty + p->nobj, 0, (size_t)(p->nx - p->nobj)), memset(p->busy + p->nobj, 0, (size_t)(p->nx - p->nobj));
		p->nobj = p->nx;
	}
	if (p->obj[num])
		return p->obj[num];
	memset(&nothing, 0, sizeof nothing);
	if (p->busy[num])   /* (it's within itself) */
		return &nothing;
	p->busy[num] = 1;
	Obj o = {0};
	Entry e = p->x[num];
	if (e.kind == 1)
		(void)parse_at(p, e.off, num, &o, !p->on, NULL);
	else if (e.kind == 2 && e.off < (size_t)p->nx && p->x[e.off].kind == 1) {   /* (all of that stream's at once) */
		int at = (int)e.off;
		Obj *s = pdf_obj(p, at);
		size_t n;
		uint8_t *d = pdf_unpacked(p, s, &n);
		int k = pdf_int(pdf_at(p, s, "N"), 0), first = pdf_int(pdf_at(p, s, "First"), 0);
		Lex l = {p, d, n, 0, 0, 0};
		long long a, b;
		for (int i = 0; d && i < k && whole(&l, &a) && whole(&l, &b); i++) {
			if (a >= p->nx || p->x[a].kind != 2 || p->x[a].off != e.off || p->obj[a] || first < 0 || (size_t)first + (size_t)b >= n)
				continue;
			Lex q = {p, d, n, (size_t)first + (size_t)b, 0, 0};
			Obj v = parse(&q, 0);
			if (a == num)
				o = v;
			else
				p->obj[a] = room(p, sizeof o), *p->obj[a] = v;
		}
		free(d);
	}
	p->busy[num] = 0;
	p->obj[num] = room(p, sizeof o), *p->obj[num] = o;
	return p->obj[num];
}

Obj *pdf_is(Pdf *p, Obj *o)
{
	for (int i = 0; o && o->t == P_REF && i < 32; i++)
		o = pdf_obj(p, o->ref.num);
	if (!o || o->t == P_REF) {
		memset(&nothing, 0, sizeof nothing);
		return &nothing;
	}
	return o;
}

Obj *pdf_raw(Pdf *p, Obj *d, const char *key)
{
	d = pdf_is(p, d);
	if (d->t == P_DICT || d->t == P_STREAM)
		for (int i = 0; i < d->n; i++)
			if (!strcmp(d->v[2 * i].s, key))
				return &d->v[2 * i + 1];
	return NULL;
}
Obj *pdf_at(Pdf *p, Obj *d, const char *key) { return pdf_is(p, pdf_raw(p, d, key)); }
Obj *pdf_nth(Pdf *p, Obj *a, int i)
{
	a = pdf_is(p, a);
	return pdf_is(p, a->t == P_ARR && i >= 0 && i < a->n ? &a->v[i] : NULL);
}
double pdf_num(const Obj *o, double other) { return o->t == P_INT ? (double)o->i : o->t == P_REAL ? o->r : other; }
int pdf_int(const Obj *o, int other)
{
	double v = pdf_num(o, other);
	return v > 2147483647 ? (v < 4294967296.0 ? (int)(uint32_t)v : other) : v < -2147483648.0 ? other : (int)v;   /* (permissions are sometimes written without their sign) */
}
int pdf_name_is(const Obj *o, const char *n) { return o && o->t == P_NAME && !strcmp(o->s, n); }

int pdf_rect(Pdf *p, Obj *a, double r[4])
{
	a = pdf_is(p, a);
	if (a->t != P_ARR || a->n < 4)
		return 0;
	double v[4];
	for (int i = 0; i < 4; i++)
		v[i] = pdf_num(pdf_nth(p, a, i), 0);
	r[0] = fmin(v[0], v[2]), r[1] = fmin(v[1], v[3]), r[2] = fmax(v[0], v[2]), r[3] = fmax(v[1], v[3]);
	return 1;
}

Obj *pdf_trailer(Pdf *p) { return &p->trailer; }
Obj *pdf_root(Pdf *p) { return pdf_at(p, &p->trailer, "Root"); }

static int utf8(char *o, uint32_t c)
{
	if (c < 0x80) return *o = (char)c, 1;
	if (c < 0x800) return o[0] = (char)(0xc0 | c >> 6), o[1] = (char)(0x80 | (c & 63)), 2;
	if (c < 0x10000) return o[0] = (char)(0xe0 | c >> 12), o[1] = (char)(0x80 | (c >> 6 & 63)), o[2] = (char)(0x80 | (c & 63)), 3;
	return o[0] = (char)(0xf0 | c >> 18), o[1] = (char)(0x80 | (c >> 12 & 63)), o[2] = (char)(0x80 | (c >> 6 & 63)), o[3] = (char)(0x80 | (c & 63)), 4;
}

static const uint16_t doc_low[8] = {0x2d8, 0x2c7, 0x2c6, 0x2d9, 0x2dd, 0x2db, 0x2da, 0x2dc},
	doc_high[33] = {0x2022, 0x2020, 0x2021, 0x2026, 0x2014, 0x2013, 0x192, 0x2044, 0x2039, 0x203a, 0x2212, 0x2030, 0x201e, 0x201c, 0x201d, 0x2018, 0x2019, 0x201a, 0x2122, 0xfb01, 0xfb02, 0x141, 0x152, 0x160, 0x178, 0x17d, 0x131, 0x142, 0x153, 0x161, 0x17e, 0xfffd, 0x20ac};

char *pdf_text(const Obj *o)
{
	const uint8_t *s = (const uint8_t *)o->s;
	int n = o->t == P_STR || o->t == P_NAME ? o->n : 0, k = 0;
	char *t = grown(NULL, (size_t)n * 3 + 4);
	if (n >= 2 && ((s[0] == 0xfe && s[1] == 0xff) || (s[0] == 0xff && s[1] == 0xfe))) {
		int big = s[0] == 0xfe;
		for (int i = 2; i + 1 < n; i += 2) {
			uint32_t c = big ? (uint32_t)s[i] << 8 | s[i + 1] : (uint32_t)s[i + 1] << 8 | s[i];
			if (c >= 0xd800 && c < 0xdc00 && i + 3 < n) {
				uint32_t d = big ? (uint32_t)s[i + 2] << 8 | s[i + 3] : (uint32_t)s[i + 3] << 8 | s[i + 2];
				if (d >= 0xdc00 && d < 0xe000)
					c = 0x10000 + ((c - 0xd800) << 10) + (d - 0xdc00), i += 2;
			}
			if (c == 27) {   /* (a language, marked: passed over) */
				for (i += 2; i + 1 < n && !((big ? s[i + 1] : s[i]) == 27 && !(big ? s[i] : s[i + 1])); i += 2)
					;
				continue;
			}
			if (c && (c < 0xd800 || c > 0xdfff))
				k += utf8(t + k, c);
		}
	} else if (n >= 3 && s[0] == 0xef && s[1] == 0xbb && s[2] == 0xbf)
		memcpy(t, s + 3, (size_t)n - 3), k = n - 3;
	else
		for (int i = 0; i < n; i++)
			if (s[i])
				k += utf8(t + k, s[i] >= 0x18 && s[i] < 0x20 ? doc_low[s[i] - 0x18] : s[i] >= 0x80 && s[i] <= 0xa0 ? doc_high[s[i] - 0x80] : s[i]);
	int m = 0;
	for (int i = 0; i < k; i++)   /* (its lines may end as Acrobat's do, with a return: ours never do) */
		if (t[i] != '\r')
			t[m++] = t[i];
		else if (i + 1 == k || t[i + 1] != '\n')
			t[m++] = '\n';
	t[m] = 0;
	return t;
}

/* ---------- pages ---------- */

static int leaf(Pdf *p, int num, double box[4], double crop[4], int hasbox, int hascrop, int turn, int deep)
{
	if (deep > 60 || num <= 0 || num >= p->nx || ++p->seen > 2 * p->nx + 64)   /* (one that's in many places, each of them in many, would never end) */
		return 0;
	Obj *d = pdf_obj(p, num);
	if (d->t != P_DICT || p->busy[num])
		return 0;
	double b[4], c[4];
	memcpy(b, box, sizeof b), memcpy(c, crop, sizeof c);
	hasbox |= pdf_rect(p, pdf_at(p, d, "MediaBox"), b), hascrop |= pdf_rect(p, pdf_at(p, d, "CropBox"), c);
	turn = pdf_int(pdf_at(p, d, "Rotate"), turn);
	Obj *k = pdf_at(p, d, "Kids");
	if (k->t == P_ARR && !pdf_name_is(pdf_at(p, d, "Type"), "Page")) {
		p->busy[num] = 1;
		for (int i = 0; i < k->n; i++)
			if (k->v[i].t == P_REF)
				leaf(p, k->v[i].ref.num, b, c, hasbox, hascrop, turn, deep + 1);
		p->busy[num] = 0;
		return 1;
	}
	if (!(p->npage & 255))
		p->page = grown(p->page, (size_t)(p->npage + 256) * sizeof *p->page);
	PdfPage *g = &p->page[p->npage++];
	g->num = num;
	if (!hasbox || b[2] - b[0] < 1 || b[3] - b[1] < 1)
		b[0] = b[1] = 0, b[2] = 612, b[3] = 792;
	memcpy(g->box, b, sizeof b);
	if (hascrop) {
		double q[4] = {fmax(b[0], c[0]), fmax(b[1], c[1]), fmin(b[2], c[2]), fmin(b[3], c[3])};
		if (q[2] - q[0] >= 1 && q[3] - q[1] >= 1)
			memcpy(g->box, q, sizeof q);
	}
	g->turn = ((turn % 360) + 360) % 360 / 90 * 90;
	return 1;
}

int pdf_pages(Pdf *p)
{
	if (p->npage < 0) {
		double z[4] = {0};
		Obj *r = pdf_raw(p, pdf_root(p), "Pages");
		p->npage = p->seen = 0;
		if (r && r->t == P_REF)
			leaf(p, r->ref.num, z, z, 0, 0, 0, 0);
	}
	return p->npage;
}
const PdfPage *pdf_page(Pdf *p, int i)
{
	static const PdfPage none = {0, {0, 0, 612, 792}, 0};
	return i >= 0 && i < pdf_pages(p) ? &p->page[i] : &none;
}
void pdf_pages_changed(Pdf *p) { p->npage = -1; }
int pdf_page_of(Pdf *p, int num)
{
	for (int i = 0; i < pdf_pages(p); i++)
		if (p->page[i].num == num)
			return i;
	return -1;
}

void pdf_page_size(const PdfPage *g, double *w, double *h)
{
	double a = g->box[2] - g->box[0], b = g->box[3] - g->box[1];
	*w = g->turn % 180 ? b : a, *h = g->turn % 180 ? a : b;
}
void pdf_to_page(const PdfPage *g, double x, double y, double *px, double *py)
{
	const double *b = g->box;
	switch (g->turn) {
	case 0: *px = b[0] + x, *py = b[3] - y; break;
	case 90: *px = b[0] + y, *py = b[1] + x; break;
	case 180: *px = b[2] - x, *py = b[1] + y; break;
	default: *px = b[2] - y, *py = b[3] - x;
	}
}
void pdf_from_page(const PdfPage *g, double px, double py, double *x, double *y)
{
	const double *b = g->box;
	switch (g->turn) {
	case 0: *x = px - b[0], *y = b[3] - py; break;
	case 90: *x = py - b[1], *y = px - b[0]; break;
	case 180: *x = b[2] - px, *y = py - b[1]; break;
	default: *x = b[3] - py, *y = b[2] - px;
	}
}

/* ---------- made ---------- */

Obj pdf_mint(long long i) { return (Obj){.t = P_INT, .i = i}; }
Obj pdf_mreal(double r) { return (Obj){.t = P_REAL, .r = isfinite(r) ? r : 0}; }
Obj pdf_mref(int num) { return num > 0 ? (Obj){.t = P_REF, .ref = {num, 0}} : (Obj){0}; }
Obj pdf_marr(void) { return (Obj){.t = P_ARR}; }
Obj pdf_mdict(void) { return (Obj){.t = P_DICT}; }
Obj pdf_mstr(Pdf *p, const void *s, size_t n) { return str_made(p, s, n); }
Obj pdf_mname(Pdf *p, const char *s)
{
	Obj o = str_made(p, s, strlen(s));
	o.t = P_NAME;
	return o;
}
Obj pdf_mtext(Pdf *p, const char *s)
{
	int plain = 1;
	for (const char *c = s; *c; c++)
		plain &= (unsigned char)*c < 0x7f && ((unsigned char)*c >= 32 || *c == '\n' || *c == '\r' || *c == '\t');
	if (plain)
		return str_made(p, s, strlen(s));
	Out o = {0};
	put(&o, "\xfe\xff", 2);
	for (const unsigned char *c = (const unsigned char *)s; *c;) {
		uint32_t v = *c++;
		int more = v >= 0xf0 ? 3 : v >= 0xe0 ? 2 : v >= 0xc0 ? 1 : 0;
		v &= more == 3 ? 7 : more == 2 ? 15 : more ? 31 : 127;
		while (more-- && (*c & 0xc0) == 0x80)
			v = v << 6 | (*c++ & 63);
		uint8_t b[4];
		int k = 2;
		if (v > 0xffff)
			v -= 0x10000, b[2] = (uint8_t)(0xdc | (v >> 8 & 3)), b[3] = (uint8_t)v, v = 0xd800 | v >> 10, k = 4;
		b[0] = (uint8_t)(v >> 8), b[1] = (uint8_t)v;
		put(&o, b, (size_t)k);
	}
	Obj r = str_made(p, o.p, o.n);
	free(o.p);
	return r;
}
Obj pdf_mstream(Pdf *p, const void *data, size_t n)
{
	uint8_t *d = room(p, n + 1);
	if (n)
		memcpy(d, data, n);
	return (Obj){.t = P_STREAM, .own = 1, .data = d, .len = n};
}
void pdf_push(Pdf *p, Obj *a, Obj v) { if (a->t == P_ARR) pushed(p, a, v); }

void pdf_set(Pdf *p, Obj *d, const char *key, Obj v)
{
	if (d->t != P_DICT && d->t != P_STREAM)
		return;
	for (int i = 0; i < d->n; i++)
		if (!strcmp(d->v[2 * i].s, key)) {
			d->v[2 * i + 1] = v;
			return;
		}
	Obj k = pdf_mname(p, key);
	int n = d->n;
	d->n = 2 * n, pushed(p, d, k), pushed(p, d, v), d->n = n + 1;
}
void pdf_unset(Obj *d, const char *key)
{
	for (int i = 0; (d->t == P_DICT || d->t == P_STREAM) && i < d->n; i++)
		if (!strcmp(d->v[2 * i].s, key)) {
			memmove(&d->v[2 * i], &d->v[2 * i + 2], (size_t)(d->n - 1 - i) * 2 * sizeof *d->v);
			d->n--;
			return;
		}
}
Obj pdf_copy(Pdf *p, const Obj *o)
{
	Obj c = *o;
	int n = o->t == P_ARR ? o->n : o->t == P_DICT || o->t == P_STREAM ? 2 * o->n : 0;
	if (o->t == P_STR || o->t == P_NAME)
		c.s = memcpy(room(p, (size_t)o->n + 1), o->s, (size_t)o->n + 1);
	if (n) {
		c.v = room(p, (size_t)n * sizeof *c.v), c.cap = n;
		for (int i = 0; i < n; i++)
			c.v[i] = pdf_copy(p, &o->v[i]);
	} else if (o->t == P_ARR || o->t == P_DICT || o->t == P_STREAM)
		c.v = NULL, c.cap = 0;
	return c;
}

/* ---------- written ---------- */

static int went(const Pdf *p, const Obj *v) { return p->gone && v->t == P_REF && v->ref.num > 0 && v->ref.num < p->nx && p->gone[v->ref.num]; }
static void spelled(Pdf *p, Out *o, const Obj *v, int num, int gen)   /* (num: whose strings: encrypted when it is; 0 not) */
{
	char t[64];
	switch (v->t) {
	case P_BOOL: puts_(o, v->i ? "true" : "false"); break;
	case P_INT: snprintf(t, sizeof t, "%lld", v->i), puts_(o, t); break;
	case P_REAL: {
		long long k = llround(v->r * 100000);
		if (fabs(v->r) > 9e12)
			k = 0;
		snprintf(t, sizeof t, "%s%lld.%05lld", k < 0 ? "-" : "", llabs(k) / 100000, llabs(k) % 100000);   /* (a point, whatever the country's) */
		size_t n = strlen(t);
		while (t[n - 1] == '0')
			n--;
		put(o, t, t[n - 1] == '.' ? n - 1 : n);
		break;
	}
	case P_STR: {
		Out e = {0};
		const uint8_t *s = (const uint8_t *)v->s;
		size_t n = (size_t)v->n;
		int hex = 0;
		if (num && p->on && p->strings)
			encrypt(p, p->strings, num, gen, s, n, &e), s = e.p, n = e.n, hex = 1;
		for (size_t i = 0; i < n && !hex; i++)
			hex = s[i] < 32 || s[i] > 126;
		put(o, hex ? "<" : "(", 1);
		for (size_t i = 0; i < n; i++)
			if (hex)
				snprintf(t, sizeof t, "%02x", s[i]), put(o, t, 2);
			else {
				if (s[i] == '(' || s[i] == ')' || s[i] == '\\')
					put(o, "\\", 1);
				put(o, &s[i], 1);
			}
		put(o, hex ? ">" : ")", 1);
		free(e.p);
		break;
	}
	case P_NAME:
		put(o, "/", 1);
		for (int i = 0; i < v->n; i++) {
			uint8_t c = (uint8_t)v->s[i];
			if (c <= 32 || c > 126 || mark_(c) || c == '#')
				snprintf(t, sizeof t, "#%02x", c), put(o, t, 3);
			else
				put(o, &c, 1);
		}
		break;
	case P_ARR:
		put(o, "[", 1);
		for (int i = 0; i < v->n; i++) {
			if (i)
				put(o, " ", 1);
			spelled(p, o, &v->v[i], num, gen);
		}
		put(o, "]", 1);
		break;
	case P_DICT:
	case P_STREAM:
		put(o, "<<", 2);
		for (int i = 0; i < v->n; i++) {
			if (v->t == P_STREAM && !strcmp(v->v[2 * i].s, "Length"))
				continue;
			spelled(p, o, &v->v[2 * i], 0, 0), put(o, " ", 1);
			const Obj *q = &v->v[2 * i + 1];
			if (p->gone && q->t == P_ARR && (!strcmp(v->v[2 * i].s, "Fields") || !strcmp(v->v[2 * i].s, "Kids"))) {   /* (without those that went with their page) */
				put(o, "[", 1);
				for (int k = 0; k < q->n; k++)
					if (!went(p, &q->v[k]))
						spelled(p, o, &q->v[k], num, gen), put(o, " ", 1);
				put(o, "]", 1);
			} else
				spelled(p, o, q, num, gen);
		}
		if (v->t == P_STREAM)
			snprintf(t, sizeof t, "/Length %zu", v->len), puts_(o, t);
		put(o, ">>", 2);
		break;
	case P_REF:
		if (went(p, v))
			puts_(o, "null");
		else
			snprintf(t, sizeof t, "%d %d R", v->ref.num, v->ref.gen), puts_(o, t);
		break;
	default: puts_(o, "null");
	}
}

static void object(Pdf *p, Out *o, int num, int gen, Obj v)
{
	char t[48];
	int plain = num == p->cryptobj && p->on;
	Out e = {0};
	uint8_t *z = NULL;
	snprintf(t, sizeof t, "%d %d obj\n", num, gen), puts_(o, t);
	if (v.t == P_STREAM && v.own) {
		if (v.own == 1 && v.len > 60 && !pdf_raw(p, &v, "Filter")) {
			uLongf n = compressBound((uLong)v.len);
			z = grown(NULL, n);
			if (compress2(z, &n, v.data, (uLong)v.len, 6) == Z_OK && n < v.len) {
				v = pdf_copy(p, &v);
				pdf_set(p, &v, "Filter", pdf_mname(p, "FlateDecode"));
				v.data = z, v.len = n;
			}
		}
		if (p->on && p->streams && !pdf_name_is(pdf_at(p, &v, "Type"), "XRef"))
			encrypt(p, p->streams, num, gen, v.data, v.len, &e), v.data = e.p, v.len = e.n;
	}
	spelled(p, o, &v, plain || (v.t == P_STREAM && pdf_name_is(pdf_at(p, &v, "Type"), "XRef")) ? 0 : num, gen);
	if (v.t == P_STREAM)
		puts_(o, "\nstream\n"), put(o, v.data, v.len), puts_(o, "\nendstream");
	puts_(o, "\nendobj\n");
	free(z), free(e.p);
}

typedef struct { int num, gen; uint8_t kind; size_t off; } Slot;   /* (kind as an Entry's) */

static void tables(Pdf *p, Out *o, Slot *s, int n, int words, size_t before, long long prev)   /* (s: by number; before: how much of the file comes ahead of o) */
{
	char t[80];
	Obj tr = pdf_copy(p, &p->trailer);
	static const char *const own[] = {"Prev", "XRefStm", "Size", "Type", "W", "Index", "Filter", "DecodeParms", "Length"};
	for (unsigned i = 0; i < sizeof own / sizeof *own; i++)
		pdf_unset(&tr, own[i]);
	size_t at = before + o->n;
	int size = p->nx;
	if (prev >= 0)
		pdf_set(p, &tr, "Prev", pdf_mint(prev));
	if (words) {
		puts_(o, "xref\n");
		for (int i = 0; i < n;) {
			int k = i + 1;
			while (k < n && s[k].num == s[k - 1].num + 1)
				k++;
			snprintf(t, sizeof t, "%d %d\n", s[i].num, k - i), puts_(o, t);
			for (; i < k; i++)
				snprintf(t, sizeof t, "%010zu %05d %c \n", s[i].kind == 1 ? s[i].off : 0, s[i].kind == 1 ? s[i].gen : 65535, s[i].kind == 1 ? 'n' : 'f'), puts_(o, t);
		}
		pdf_set(p, &tr, "Size", pdf_mint(size));
		puts_(o, "trailer\n"), spelled(p, o, &tr, 0, 0), puts_(o, "\n");
	} else {
		Out d = {0};
		Obj ix = pdf_marr(), w = pdf_marr();
		for (int i = 0; i <= n; i++) {
			Slot q = i < n ? s[i] : (Slot){size, 0, 1, at};
			if (!i || q.num != s[i - 1].num + 1)
				pdf_push(p, &ix, pdf_mint(q.num)), pdf_push(p, &ix, pdf_mint(0));
			ix.v[ix.n - 1].i++;
			uint8_t b[10] = {q.kind == 3 ? 0 : q.kind};
			for (int k = 0; k < 6; k++)
				b[1 + k] = (uint8_t)((unsigned long long)q.off >> (40 - 8 * k));
			b[7] = (uint8_t)(q.gen >> 16), b[8] = (uint8_t)(q.gen >> 8), b[9] = (uint8_t)q.gen;
			put(&d, b, 10);
		}
		Obj x = pdf_mstream(p, d.p, d.n);
		free(d.p);
		for (int i = 0; i < tr.n; i++)
			pdf_set(p, &x, tr.v[2 * i].s, tr.v[2 * i + 1]);
		pdf_push(p, &w, pdf_mint(1)), pdf_push(p, &w, pdf_mint(6)), pdf_push(p, &w, pdf_mint(3));
		pdf_set(p, &x, "Type", pdf_mname(p, "XRef")), pdf_set(p, &x, "W", w), pdf_set(p, &x, "Index", ix), pdf_set(p, &x, "Size", pdf_mint(size + 1));
		object(p, o, size, 0, x);
	}
	snprintf(t, sizeof t, "startxref\n%zu\n%%%%EOF\n", at), puts_(o, t);
}

static void reached(Pdf *p, const Obj *o, uint8_t *in, int **todo, int *n)
{
	int k = o->t == P_ARR ? o->n : o->t == P_DICT || o->t == P_STREAM ? 2 * o->n : 0;
	if (o->t == P_REF && o->ref.num > 0 && o->ref.num < p->nx && !in[o->ref.num] && !p->gone[o->ref.num]) {
		in[o->ref.num] = 1;
		if (!(*n & 1023))
			*todo = grown(*todo, (size_t)(*n + 1024) * sizeof **todo);
		(*todo)[(*n)++] = o->ref.num;
	}
	for (int i = 0; i < k; i++)
		reached(p, &o->v[i], in, todo, n);
}

static void box_went(Pdf *p, const Obj *r)   /* (and the field above it, when that was its last box) */
{
	for (int deep = 0; deep < 20 && r && r->t == P_REF && r->ref.num > 0 && r->ref.num < p->nx && !p->gone[r->ref.num]; deep++) {
		int num = r->ref.num, left = 0;
		Obj *k = deep ? pdf_at(p, pdf_obj(p, num), "Kids") : NULL;
		for (int i = 0; k && k->t == P_ARR && i < k->n; i++)
			left |= !went(p, &k->v[i]);
		if (left || pdf_name_is(pdf_at(p, pdf_obj(p, num), "Type"), "Page"))
			return;
		p->gone[num] = 1;
		r = pdf_raw(p, pdf_obj(p, num), "Parent");
	}
}

uint8_t *pdf_whole(Pdf *p, size_t *size)
{
	uint8_t *in = calloc((size_t)p->nx + 1, 1);
	int *todo = NULL, n = 0, nx = p->nx, ns = 0;
	Slot *s = grown(NULL, (size_t)(nx + nx / 100 + 8) * sizeof *s);
	if (!in)
		abort();
	if (!(p->gone = calloc((size_t)nx + 1, 1)))
		abort();
	for (int i = 1; i < nx; i++)
		p->gone[i] = pdf_name_is(pdf_at(p, pdf_obj(p, i), "Type"), "Page");
	for (int i = 0; i < pdf_pages(p); i++)
		p->gone[p->page[i].num] = 0;
	for (int i = 1; i < nx; i++)   /* (a page's boxes go with it, and what was typed in them) */
		if (p->gone[i] && pdf_name_is(pdf_at(p, pdf_obj(p, i), "Type"), "Page")) {
			Obj *l = pdf_at(p, pdf_obj(p, i), "Annots");
			for (int k = 0; l && l->t == P_ARR && k < l->n; k++)
				box_went(p, &l->v[k]);
		}
	static const char *const keep[] = {"Root", "Info", "Encrypt"};
	for (int i = 0; i < 3; i++) {
		Obj *r = pdf_raw(p, &p->trailer, keep[i]);
		if (r)
			reached(p, r, in, &todo, &n);
	}
	for (int i = 0; i < n; i++)
		reached(p, pdf_obj(p, todo[i]), in, &todo, &n);
	Out o = {0};
	char t[32];
	snprintf(t, sizeof t, "%%PDF-%s\n%%\xe2\xe3\xcf\xd3\n", p->version >= 20 ? "2.0" : "1.7"), puts_(&o, t);
	s[ns++] = (Slot){0, 0, 3, 0};
	int *small = grown(NULL, (size_t)(n + 1) * sizeof *small), nsmall = 0;
	for (int i = 1; i < nx; i++) {
		if (!in[i])
			continue;
		Obj *v = pdf_obj(p, i);
		int gen = p->x[i].kind == 1 ? p->x[i].gen : 0;
		if (v->t == P_STREAM || gen || (p->on && i == p->cryptobj)) {
			s[ns++] = (Slot){i, gen, 1, o.n};
			object(p, &o, i, gen, *v);
		} else
			small[nsmall++] = i, s[ns++] = (Slot){i, 0, 2, 0};
	}
	/* the small ones, a hundred to a stream */
	int *where = grown(NULL, (size_t)(nx + 1) * sizeof *where), *nth = grown(NULL, (size_t)(nx + 1) * sizeof *nth), more = nx;
	for (int i = 0; i < nsmall; i += 100, more++) {
		Out head = {0}, body = {0};
		int k = nsmall - i < 100 ? nsmall - i : 100;
		for (int j = 0; j < k; j++) {
			char q[48];
			snprintf(q, sizeof q, "%d %zu ", small[i + j], body.n), puts_(&head, q);
			spelled(p, &body, pdf_obj(p, small[i + j]), 0, 0), puts_(&body, "\n");
			where[small[i + j]] = more, nth[small[i + j]] = j;
		}
		size_t first = head.n;
		put(&head, body.p, body.n);
		Obj x = pdf_mstream(p, head.p, head.n);
		pdf_set(p, &x, "Type", pdf_mname(p, "ObjStm")), pdf_set(p, &x, "N", pdf_mint(k)), pdf_set(p, &x, "First", pdf_mint((long long)first));
		s[ns++] = (Slot){more, 0, 1, o.n};
		object(p, &o, more, 0, x);
		free(head.p), free(body.p);
	}
	for (int i = 0; i < ns; i++)
		if (s[i].kind == 2)
			s[i].off = (size_t)where[s[i].num], s[i].gen = nth[s[i].num];
	p->nx = more;
	tables(p, &o, s, ns, 0, 0, -1);
	p->nx = nx;
	free(p->gone), p->gone = NULL;
	free(in), free(todo), free(s), free(small), free(where), free(nth);
	*size = o.n;
	return o.p;
}

/* ---------- opened ---------- */

static void let_go(Pdf *p)
{
	while (p->mem) {
		Chunk *c = p->mem;
		p->mem = c->next, free(c);
	}
	p->nobj = p->nx = 0, p->npage = -1, p->trailer = pdf_mdict();
}

static int load(Pdf *p)
{
	let_go(p);
	p->rebuilt = p->on = p->cryptobj = 0, p->table = 1;
	const uint8_t *h = found(p->buf, p->n < 4096 ? p->n : 4096, "%PDF-");
	p->version = h && h + 8 < p->buf + p->n && isdigit(h[5]) && isdigit(h[7]) ? (h[5] - '0') * 10 + h[7] - '0' : 14;
	int ok = read_tables(p), why;
	for (int i = 1; ok && i < p->nx; i++)   /* (each where it's said to be) */
		if (p->x[i].kind == 1) {
			Lex l = {p, p->buf, p->n, p->x[i].off, 0, 0};
			long long a, b;
			if (!p->x[i].off)
				p->x[i].kind = 3;
			else if (l.at >= p->n || !whole(&l, &a) || !whole(&l, &b) || !word(&l, "obj") || a != i)
				ok = 0;
		}
	if (ok) {
		why = unlock(p, p->password);
		if (why == PDF_PASSWORD || why == PDF_LOCKED)
			return why;
		p->nobj = 0;
		ok = pdf_pages(p) > 0;
	}
	if (!ok) {
		let_go(p);
		rebuild(p);
		why = unlock(p, p->password);
		if (why != PDF_OK)
			return why;
		p->nobj = 0, p->npage = -1;
		if (!pdf_pages(p))   /* (no tree of them: those there are) */
			for (int i = 1; i < p->nx; i++)
				if (pdf_name_is(pdf_at(p, pdf_obj(p, i), "Type"), "Page")) {
					double z[4] = {0};
					p->seen = 0, leaf(p, i, z, z, 0, 0, 0, 0);
				}
		if (!p->npage)
			return PDF_BAD;
	}
	return PDF_OK;
}

Pdf *pdf_open(const uint8_t *data, size_t n, const char *password, int *why)
{
	Pdf *p = calloc(1, sizeof *p);
	if (!p)
		abort();
	p->buf = grown(NULL, p->cap = n + 1), p->n = n, memcpy(p->buf, data, n);
	p->password = strdup(password ? password : "");
	p->mark = grown(NULL, sizeof *p->mark), p->nmark = 1, p->mark[0] = (Mark){n, "", 0};
	int r = found(p->buf, n < 4096 ? n : 4096, "%PDF-") ? load(p) : PDF_BAD;
	if (why)
		*why = r;
	if (r != PDF_OK) {
		pdf_free(p);
		return NULL;
	}
	return p;
}

Pdf *pdf_blank(void)
{
	static const char t[] = "%PDF-1.7\n%\xe2\xe3\xcf\xd3\n1 0 obj\n<</Type/Catalog/Pages 2 0 R>>\nendobj\n2 0 obj\n<</Type/Pages/Count 0/Kids[]>>\nendobj\nxref\n0 3\n0000000000 65535 f \n0000000015 00000 n \n0000000060 00000 n \ntrailer\n<</Size 3/Root 1 0 R>>\nstartxref\n106\n%%EOF\n";
	Pdf *p = calloc(1, sizeof *p);
	if (!p)
		abort();
	p->n = sizeof t - 1, p->buf = grown(NULL, p->cap = p->n + 1), memcpy(p->buf, t, p->n);
	p->password = strdup("");
	p->mark = grown(NULL, sizeof *p->mark), p->nmark = 1, p->mark[0] = (Mark){p->n, "", 0};
	let_go(p);
	(void)read_tables(p);
	return p;
}

void pdf_free(Pdf *p)
{
	if (!p)
		return;
	let_go(p);
	free(p->buf), free(p->x), free(p->obj), free(p->dirty), free(p->busy), free(p->page), free(p->mark), free(p->password), free(p->map), free(p->todo), free(p);
}

const uint8_t *pdf_bytes(const Pdf *p, size_t *n) { return *n = p->n, p->buf; }
unsigned pdf_state(const Pdf *p) { return p->mark[p->at].id; }
int pdf_encrypted(const Pdf *p) { return p->on; }
int pdf_may_change(const Pdf *p) { return !p->on || p->owner || (p->perms & 8) != 0; }
int pdf_signed(Pdf *p) { return (pdf_int(pdf_at(p, pdf_at(p, pdf_root(p), "AcroForm"), "SigFlags"), 0) & 1) != 0; }

/* ---------- changed ---------- */

int pdf_new(Pdf *p, Obj o)
{
	int num = p->nx < 1 ? 1 : p->nx;
	entries(p, num + 1);
	(void)pdf_obj(p, num);
	p->x[num] = (Entry){0};
	p->obj[num] = room(p, sizeof o), *p->obj[num] = o, p->dirty[num] = 1;
	return num;
}

Obj *pdf_touch(Pdf *p, int num)
{
	Obj *o = pdf_obj(p, num);
	if (num > 0 && num < p->nobj)
		p->dirty[num] = 1;
	return o;
}

int pdf_commit(Pdf *p, const char *what)
{
	int any = 0, pages = pdf_pages(p);
	uint8_t *had = NULL;
	const size_t was = p->n;
	for (int i = 0; i < p->nobj; i++)
		any |= p->dirty[i];
	if (!any)
		return 0;
	if (p->rebuilt)   /* (nothing can be added after tables that are no good: written anew first) */
		had = p->buf, p->buf = pdf_whole(p, &p->n), p->cap = p->n + 1;
	else {
		Out o = {0};
		Slot *s = grown(NULL, (size_t)p->nobj * sizeof *s);
		int n = 0, table = p->table;
		puts_(&o, "\n");
		int many = p->nobj;
		for (int i = 1; i < many; i++)
			if (p->dirty[i]) {
				int gen = p->x[i].kind == 1 ? p->x[i].gen : 0;
				s[n++] = (Slot){i, gen, 1, p->n + o.n - p->base};
				object(p, &o, i, gen, *p->obj[i]);
			}
		tables(p, &o, s, n, table, p->n - p->base, (long long)p->last);
		free(s);
		if (p->n + o.n + 1 > p->cap)
			p->buf = grown(p->buf, p->cap = (p->n + o.n) + (p->n + o.n) / 8 + 4096);
		memcpy(p->buf + p->n, o.p, o.n), p->n += o.n;
		free(o.p);
	}
	if (load(p) != PDF_OK || pdf_pages(p) < pages) {   /* (what's been written can't all be read, as in a file with parts of it gone: it stays as it was) */
		if (had)
			free(p->buf), p->buf = had, p->cap = was + 1;
		p->n = was, p->nmark = p->at + 1;
		(void)load(p);
		return 0;
	}
	if (had)   /* (what was there before this can't be gone back to) */
		free(had), p->at = 0, p->mark[0].n = 0;
	p->mark = grown(p->mark, (size_t)(p->at + 2) * sizeof *p->mark);
	p->nmark = ++p->at + 1;
	p->mark[p->at].n = p->n, p->mark[p->at].id = ++p->ids;
	snprintf(p->mark[p->at].what, sizeof p->mark[p->at].what, "%.60s", what);
	return 1;
}

const char *pdf_undo_name(const Pdf *p, int redo)
{
	if (redo)
		return p->at + 1 < p->nmark ? p->mark[p->at + 1].what : NULL;
	return p->at > 0 && p->mark[p->at - 1].n ? p->mark[p->at].what : NULL;
}

int pdf_undo(Pdf *p, int redo)
{
	if (!pdf_undo_name(p, redo))
		return 0;
	p->at += redo ? 1 : -1;
	p->n = p->mark[p->at].n;
	return load(p) == PDF_OK;
}

/* ---------- from another ---------- */

static int brought(Pdf *to, int num)
{
	if (num <= 0 || num >= to->nmap)
		return 0;
	if (!to->map[num]) {
		if (pdf_name_is(pdf_at(to->from, pdf_obj(to->from, num), "Type"), "Page"))
			return 0;
		to->map[num] = pdf_new(to, (Obj){0});
		if (to->ntodo == to->ctodo)
			to->todo = grown(to->todo, (size_t)(to->ctodo = to->ctodo * 2 + 64) * sizeof *to->todo);
		to->todo[to->ntodo][0] = num, to->todo[to->ntodo++][1] = to->map[num];
	}
	return to->map[num];
}

static Obj bring(Pdf *to, const Obj *o)
{
	if (o->t == P_REF)
		return pdf_mref(brought(to, o->ref.num));
	Obj c = *o;
	int n = o->t == P_ARR ? o->n : o->t == P_DICT || o->t == P_STREAM ? 2 * o->n : 0;
	if (o->t == P_STR || o->t == P_NAME)
		c.s = memcpy(room(to, (size_t)o->n + 1), o->s, (size_t)o->n + 1);
	c.cap = n, c.v = n ? room(to, (size_t)n * sizeof *c.v) : c.v;
	for (int i = 0; i < n; i++)
		c.v[i] = bring(to, &o->v[i]);
	if (o->t == P_STREAM) {
		size_t k;
		uint8_t *d = stored(to->from, (Obj *)(uintptr_t)o, &k);
		c.own = o->own == 1 ? 1 : 2, c.data = memcpy(room(to, k + 1), d, k + 1), c.len = k, c.num = c.gen = 0;
		free(d);
	}
	return c;
}

static void from_(Pdf *to, Pdf *from)
{
	if (to->from != from)
		pdf_import_done(to);
	if (from->nx > to->nmap) {
		to->map = grown(to->map, (size_t)from->nx * sizeof *to->map);
		memset(to->map + to->nmap, 0, (size_t)(from->nx - to->nmap) * sizeof *to->map), to->nmap = from->nx;
	}
	to->from = from;
}

void pdf_import_as(Pdf *to, int num, int is) { if (num > 0 && num < to->nmap) to->map[num] = is; }

static void bring_all(Pdf *to)
{
	while (to->ntodo) {
		int *q = to->todo[--to->ntodo], a = q[0], b = q[1];
		Obj v = bring(to, pdf_obj(to->from, a));
		*to->obj[b] = v;
	}
}

int pdf_import(Pdf *to, Pdf *from, int num)
{
	from_(to, from);
	int r = num ? brought(to, num) : 0;
	bring_all(to);
	return r;
}

Obj pdf_bring(Pdf *to, Pdf *from, const Obj *o)
{
	from_(to, from);
	Obj r = bring(to, o);
	bring_all(to);
	return r;
}

void pdf_import_done(Pdf *to)
{
	free(to->map);
	to->map = NULL, to->nmap = 0, to->from = NULL, to->ntodo = 0;
}
