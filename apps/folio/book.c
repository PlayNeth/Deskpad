/* Books (.epub): web pages in a zip, in an order. They're read into a document of Write's and laid out on pages by it, so what's here is
 * only the reading: a forgiving look at the pages' tags, and as much of their styles as a book needs. */
#define _GNU_SOURCE
#include "source.h"
#include "../../common/i18n.h"
#include "../../common/imgio.h"
#include "../../common/util.h"
#include "../write/files.h"
#include "../write/lay.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

double book_size = 12;
int book_sans;

static Zip zip;
static int open_;
static Doc *doc;
static char base[600], title_[300], author_[300];
typedef struct { char *id, *href, *type; int nav; } Item;
static Item *item; static int nitem;
static int *spine; static int nspine;
static char *toc;                        /* (the old kind's contents) */
typedef struct { char *key; int para; } Anchor;
static Anchor *anchor_; static int nanchor;

static void *grown(void *p, size_t n)
{
	if (!(p = realloc(p, n ? n : 1)))
		abort();
	return p;
}

/* ---------- tags and text, one at a time ---------- */

enum { H_END, H_TEXT, H_OPEN, H_CLOSE };
typedef struct {
	const char *s, *e;
	char tag[32];
	int empty;                       /* (closed at once: <br/>) */
	struct { char k[32]; char *v; } at[24]; int nat;
	Buf text;
} Html;

static const struct { const char *n; int c; } names[] = {{"nbsp", 0xa0}, {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"mdash", 0x2014}, {"ndash", 0x2013}, {"hellip", 0x2026}, {"lsquo", 0x2018}, {"rsquo", 0x2019}, {"ldquo", 0x201c}, {"rdquo", 0x201d}, {"laquo", 0xab}, {"raquo", 0xbb}, {"bull", 0x2022}, {"middot", 0xb7}, {"copy", 0xa9}, {"reg", 0xae}, {"trade", 0x2122}, {"deg", 0xb0}, {"shy", 0xad}, {"aacute", 0xe1}, {"eacute", 0xe9}, {"iacute", 0xed}, {"oacute", 0xf3}, {"uacute", 0xfa}, {"atilde", 0xe3}, {"otilde", 0xf5}, {"ccedil", 0xe7}, {"acirc", 0xe2}, {"ecirc", 0xea}, {"ocirc", 0xf4}, {"agrave", 0xe0}, {"egrave", 0xe8}, {"ntilde", 0xf1}, {"uuml", 0xfc}, {"ouml", 0xf6}, {"auml", 0xe4}, {"szlig", 0xdf}, {"Eacute", 0xc9}, {"Aacute", 0xc1}, {"times", 0xd7}, {"frac12", 0xbd}, {"sect", 0xa7}, {"para", 0xb6}, {"ensp", 0x2002}, {"emsp", 0x2003}, {"thinsp", 0x2009}, {"zwnj", 0x200c}, {"zwj", 0x200d}, {"euro", 0x20ac}, {"pound", 0xa3}, {"dagger", 0x2020}, {"minus", 0x2212}};

static void letter(Buf *b, uint32_t c)
{
	char t[4];
	int n = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
	if (!c || c > 0x10ffff || (c >= 0xd800 && c < 0xe000))
		return;
	if (n == 1)
		t[0] = (char)c;
	for (int i = n - 1; n > 1 && i > 0; i--)
		t[i] = (char)(0x80 | (c & 63)), c >>= 6;
	if (n > 1)
		t[0] = (char)((n == 2 ? 0xc0 : n == 3 ? 0xe0 : 0xf0) | c);
	buf_add(b, t, (size_t)n);
}

static void plain(Buf *b, const char *s, const char *e)   /* (with what's written &so; as itself) */
{
	while (s < e) {
		const char *a = memchr(s, '&', (size_t)(e - s)), *z;
		buf_add(b, s, (size_t)((a ? a : e) - s));
		if (!a)
			return;
		z = a + 1;
		while (z < e && z - a < 12 && (isalnum((unsigned char)*z) || *z == '#'))
			z++;
		s = a + 1;
		if (z < e && *z == ';' && z > a + 1) {
			if (a[1] == '#') {
				letter(b, (uint32_t)strtoul(a + 2 + (a[2] == 'x' || a[2] == 'X'), NULL, a[2] == 'x' || a[2] == 'X' ? 16 : 10)), s = z + 1;
				continue;
			}
			for (unsigned i = 0; i < sizeof names / sizeof *names; i++)
				if (strlen(names[i].n) == (size_t)(z - a - 1) && !memcmp(names[i].n, a + 1, (size_t)(z - a - 1))) {
					letter(b, (uint32_t)names[i].c), s = z + 1;
					break;
				}
			if (s == z + 1)
				continue;
		}
		buf_add(b, "&", 1);
	}
}

static const char *past(const char *s, const char *e, const char *w)
{
	const char *p = s < e ? memmem(s, (size_t)(e - s), w, strlen(w)) : NULL;
	return p ? p + strlen(w) : e;
}

static void attrs_free(Html *h)
{
	for (int i = 0; i < h->nat; i++)
		free(h->at[i].v);
	h->nat = 0;
}

static int html_next(Html *h)
{
	attrs_free(h), h->text.n = 0;
	for (;;) {
		if (h->s >= h->e)
			return H_END;
		if (*h->s != '<') {
			const char *z = memchr(h->s, '<', (size_t)(h->e - h->s));
			z = z ? z : h->e;
			plain(&h->text, h->s, z), h->s = z;
			return H_TEXT;
		}
		if (h->e - h->s > 3 && !memcmp(h->s, "<!--", 4))
			h->s = past(h->s + 4, h->e, "-->");
		else if (h->e - h->s > 8 && !memcmp(h->s, "<![CDATA[", 9)) {
			const char *z = past(h->s + 9, h->e, "]]>"), *w = z > h->s + 11 && z[-1] == '>' ? z - 3 : z;
			buf_add(&h->text, h->s + 9, (size_t)(w - h->s - 9)), h->s = z;
			return H_TEXT;
		} else if (h->e - h->s > 1 && (h->s[1] == '!' || h->s[1] == '?'))
			h->s = past(h->s, h->e, ">");
		else
			break;
	}
	const char *s = h->s + 1, *e = h->e;
	int shut = s < e && *s == '/';
	size_t k = 0;
	s += shut;
	while (s < e && !isspace((unsigned char)*s) && *s != '>' && *s != '/') {
		if (*s == ':')   /* (whatever its prefix) */
			k = 0;
		else if (k + 1 < sizeof h->tag)
			h->tag[k++] = (char)tolower((unsigned char)*s);
		s++;
	}
	h->tag[k] = 0, h->empty = 0;
	while (s < e && *s != '>') {
		if (isspace((unsigned char)*s) || *s == '/') {
			h->empty = *s == '/', s++;
			continue;
		}
		h->empty = 0;
		const char *a = s;
		while (s < e && !isspace((unsigned char)*s) && *s != '=' && *s != '>' && *s != '/')
			s++;
		const char *z = s, *c = memchr(a, ':', (size_t)(z - a));
		a = c ? c + 1 : a;
		while (s < e && isspace((unsigned char)*s))
			s++;
		Buf v = {0};
		if (s < e && *s == '=') {
			s++;
			while (s < e && isspace((unsigned char)*s))
				s++;
			const char *f = s;
			if (s < e && (*s == '"' || *s == '\'')) {
				const char *q = memchr(s + 1, *s, (size_t)(e - s - 1));
				q = q ? q : e;
				plain(&v, s + 1, q), s = q < e ? q + 1 : e;
			} else {
				while (s < e && !isspace((unsigned char)*s) && *s != '>')
					s++;
				plain(&v, f, s);
			}
		}
		if (h->nat < 24 && z > a) {
			setf(h->at[h->nat].k, sizeof h->at[0].k, "%.*s", (int)(z - a < 31 ? z - a : 31), a);
			h->at[h->nat++].v = strdup(buf_str(&v));
		}
		free(v.p);
		if (s == a && s < e)
			s++;
	}
	h->s = s < e ? s + 1 : e;
	return shut ? H_CLOSE : H_OPEN;
}
static const char *attr(const Html *h, const char *k)
{
	for (int i = 0; i < h->nat; i++)
		if (!strcasecmp(h->at[i].k, k))
			return h->at[i].v;
	return NULL;
}

/* ---------- names within the zip ---------- */

static void path_of(char *out, size_t n, const char *from, const char *href)   /* (from: the file it's said in; what's after # stays) */
{
	char t[1200];
	const char *b = strrchr(from, '/');
	size_t k = 0;
	setf(t, sizeof t, "%.*s%s", *href == '/' ? 0 : (int)(b ? b - from + 1 : 0), from, *href == '/' ? href + 1 : href);
	for (char *s = t; *s && k + 1 < n;) {
		if (!strncmp(s, "./", 2))
			s += 2;
		else if (!strncmp(s, "../", 3)) {
			k -= k > 0;
			while (k && out[k - 1] != '/')
				k--;
			s += 3;
		} else {
			while (*s && k + 1 < n) {
				char c = *s++;
				if (c == '%' && isxdigit((unsigned char)s[0]) && isxdigit((unsigned char)s[1])) {
					char x[3] = {s[0], s[1], 0};
					c = (char)strtol(x, NULL, 16), s += 2;
				}
				out[k++] = c;
				if (c == '/' || c == '#')
					break;
			}
		}
	}
	out[k] = 0;
}

static void anchored(const char *key, int para)
{
	if (!(nanchor & 255))
		anchor_ = grown(anchor_, (size_t)(nanchor + 256) * sizeof *anchor_);
	anchor_[nanchor++] = (Anchor){strdup(key), para};
}
static int by_key(const void *a, const void *b) { return strcmp(((const Anchor *)a)->key, ((const Anchor *)b)->key); }
static int para_of(const char *key)
{
	Anchor k = {(char *)(uintptr_t)key, 0}, *f = nanchor ? bsearch(&k, anchor_, (size_t)nanchor, sizeof k, by_key) : NULL;
	if (!f && strchr(key, '#')) {   /* (the file, when the place in it isn't there) */
		char t[1300];
		setf(t, sizeof t, "%.*s", (int)strcspn(key, "#"), key);
		return para_of(t);
	}
	return f ? f->para : -1;
}

/* ---------- styles ---------- */

enum { S_BOLD = 1, S_ITALIC = 2, S_ALIGN = 4, S_INDENT = 8, S_LEFT = 16, S_RIGHT = 32, S_BEFORE = 64, S_AFTER = 128, S_SIZE = 256, S_UNDER = 512, S_HIDE = 1024, S_BREAK = 2048, S_VERT = 4096, S_COLOR = 8192, S_CAPS = 16384, S_LIST = 32768 };
typedef struct { float v; char u; } Len;   /* (u: 'e' ems, 'p' points, '%' ) */
typedef struct { unsigned has; int bold, italic, align, under, strike, hide, breaks, vert, caps, plain; uint32_t color; Len indent, left, right, before, after, size; } Style_;
typedef struct { char tag[16], cls[48]; Style_ s; } Rule;
static Rule *rule; static int nrule;

static Len length(const char *v)
{
	char *e;
	Len l = {0, 'p'};
	double sign = 1, r = 0, f = 1;
	while (isspace((unsigned char)*v))
		v++;
	if (*v == '-' || *v == '+')
		sign = *v++ == '-' ? -1 : 1;
	for (e = (char *)(uintptr_t)v; isdigit((unsigned char)*e); e++) r = r * 10 + *e - '0';
	if (*e == '.')
		for (e++; isdigit((unsigned char)*e); e++) r += (*e - '0') * (f /= 10);
	r *= sign;
	if (!strncmp(e, "em", 2) || !strncmp(e, "rem", 3)) l.u = 'e';
	else if (*e == '%') l.u = '%';
	else if (!strncmp(e, "px", 2)) r *= 0.75;
	else if (!strncmp(e, "cm", 2)) r *= 28.35;
	else if (!strncmp(e, "mm", 2)) r *= 2.835;
	else if (!strncmp(e, "in", 2)) r *= 72;
	else if (!strncmp(e, "ex", 2)) l.u = 'e', r *= 0.5;
	l.v = (float)r;
	return l;
}

static uint32_t css_color(const char *v)
{
	unsigned c;
	if (*v == '#' && sscanf(v + 1, "%x", &c) == 1) {
		size_t n = strspn(v + 1, "0123456789abcdefABCDEF");
		return n == 3 ? (c >> 8 & 15) * 0x110000 | (c >> 4 & 15) * 0x1100 | (c & 15) * 0x11 : c & 0xffffff;
	}
	return !strncmp(v, "red", 3) ? 0xff0000 : !strncmp(v, "blue", 4) ? 0xff : !strncmp(v, "green", 5) ? 0x8000 : !strncmp(v, "gray", 4) || !strncmp(v, "grey", 4) ? 0x808080 : AUTO_COLOR;
}

static void declared(Style_ *s, const char *p, const char *e)   /* ("font-weight: bold; ...") */
{
	while (p < e) {
		const char *z = memchr(p, ';', (size_t)(e - p)), *c;
		z = z ? z : e;
		c = memchr(p, ':', (size_t)(z - p));
		if (c) {
			char k[40], v[120];
			while (p < c && isspace((unsigned char)*p))
				p++;
			size_t n = 0;
			for (const char *q = p; q < c && n < 39 && !isspace((unsigned char)*q); q++)
				k[n++] = (char)tolower((unsigned char)*q);
			k[n] = 0, n = 0;
			for (c++; c < z && isspace((unsigned char)*c); c++)
				;
			while (c < z && n < 119)
				v[n++] = (char)tolower((unsigned char)*c++);
			v[n] = 0;
#define IS(w) (!strncmp(v, w, strlen(w)))
			if (!strcmp(k, "font-weight")) s->has |= S_BOLD, s->bold = IS("bold") || atoi(v) >= 600;
			else if (!strcmp(k, "font-style")) s->has |= S_ITALIC, s->italic = IS("italic") || IS("oblique");
			else if (!strcmp(k, "text-align")) s->has |= S_ALIGN, s->align = IS("center") ? A_CENTER : IS("right") || IS("end") ? A_END : IS("justify") ? A_JUSTIFY : A_START;
			else if (!strcmp(k, "text-indent")) s->has |= S_INDENT, s->indent = length(v);
			else if (!strcmp(k, "margin-left") || !strcmp(k, "padding-left")) s->has |= S_LEFT, s->left = length(v);
			else if (!strcmp(k, "margin-right")) s->has |= S_RIGHT, s->right = length(v);
			else if (!strcmp(k, "margin-top")) s->has |= S_BEFORE, s->before = length(v);
			else if (!strcmp(k, "margin-bottom")) s->has |= S_AFTER, s->after = length(v);
			else if (!strcmp(k, "margin")) {
				Len m[4];
				int i = 0;
				for (char *q = v; *q && i < 4; i++) {
					m[i] = length(q);
					q += strcspn(q, " \t\n"), q += strspn(q, " \t\n");
				}
				if (i) {
					s->has |= S_BEFORE | S_AFTER | S_LEFT | S_RIGHT;
					s->before = m[0], s->right = m[i > 1 ? 1 : 0], s->after = m[i > 2 ? 2 : 0], s->left = m[i > 3 ? 3 : i > 1 ? 1 : 0];
				}
			} else if (!strcmp(k, "font-size")) {
				static const struct { const char *n; float v; } z_[] = {{"xx-small", 0.6f}, {"x-small", 0.75f}, {"small", 0.89f}, {"medium", 1}, {"large", 1.2f}, {"x-large", 1.5f}, {"xx-large", 2}};
				s->has |= S_SIZE, s->size = length(v);
				for (int i = 0; i < 7; i++)
					if (IS(z_[i].n))
						s->size = (Len){z_[i].v, 'e'};
				if (IS("smaller")) s->size = (Len){0.85f, 'e'};
			} else if (!strncmp(k, "text-decoration", 15)) s->has |= S_UNDER, s->under = strstr(v, "underline") != NULL, s->strike = strstr(v, "line-through") != NULL;
			else if (!strcmp(k, "display")) s->has |= S_HIDE, s->hide = IS("none");
			else if (!strcmp(k, "page-break-before") || !strcmp(k, "break-before")) s->has |= S_BREAK, s->breaks = IS("always") || IS("page") || IS("left") || IS("right");
			else if (!strcmp(k, "vertical-align")) s->has |= S_VERT, s->vert = IS("super") ? 1 : IS("sub") ? 2 : 0;
			else if (!strcmp(k, "color")) s->has |= S_COLOR, s->color = css_color(v);
			else if (!strcmp(k, "list-style") || !strcmp(k, "list-style-type")) s->has |= S_LIST, s->plain = strstr(v, "none") != NULL;
			else if (!strcmp(k, "font-variant")) s->has |= S_CAPS, s->caps = IS("small-caps");
#undef IS
		}
		p = z + 1;
	}
}

static void sheet(const char *s, const char *e)
{
	while (s < e) {
		while (s < e && isspace((unsigned char)*s))
			s++;
		if (e - s > 1 && s[0] == '/' && s[1] == '*') {
			s = past(s + 2, e, "*/");
			continue;
		}
		const char *b = s < e ? memchr(s, '{', (size_t)(e - s)) : NULL;
		if (!b)
			return;
		if (*s == '@') {   /* (a rule of another sort: past all of it; @import and the like end at once) */
			const char *c = memchr(s, ';', (size_t)(b - s));
			if (c) {
				s = c + 1;
				continue;
			}
			int d = 1;
			for (s = b + 1; s < e && d; s++)
				d += (*s == '{') - (*s == '}');
			continue;
		}
		const char *z = memchr(b, '}', (size_t)(e - b));
		z = z ? z : e;
		Style_ st = {0};
		declared(&st, b + 1, z);
		for (const char *p = s; st.has && p < b;) {   /* (each of those it's for: a tag, a class or both; others aren't looked at) */
			const char *c = memchr(p, ',', (size_t)(b - p));
			c = c ? c : b;
			while (p < c && isspace((unsigned char)*p)) p++;
			const char *q = c;
			while (q > p && isspace((unsigned char)q[-1])) q--;
			int ok = q > p;
			for (const char *r = p; r < q; r++)
				ok &= isalnum((unsigned char)*r) || *r == '.' || *r == '-' || *r == '_';
			if (ok) {
				Rule r = {.s = st};
				const char *d = memchr(p, '.', (size_t)(q - p));
				setf(r.tag, sizeof r.tag, "%.*s", (int)((d ? d : q) - p), p), setf(r.cls, sizeof r.cls, "%.*s", d ? (int)(q - d - 1) : 0, d ? d + 1 : "");
				if (!(nrule & 63))
					rule = grown(rule, (size_t)(nrule + 64) * sizeof *rule);
				rule[nrule++] = r;
			}
			p = c + 1;
		}
		s = z + 1;
	}
}

/* ---------- a page of the web, into the document ---------- */

typedef struct { char tag[16]; Look l; Set s; int block, pre, hide, list, count, shut; } Level;
static Level st[128];
static int nst, cur, space_, breaks;
static TableIn *tab;
static int deep_, cell_r, cell_c, down[64], wide_[64];   /* (tables within tables; the cell that's filled; cells that go on down from the rows above) */
static char here[1024];

#define TW(pt) ((int32_t)lround((pt) * 20))
static double points(Len l, double em) { return l.u == 'e' ? l.v * em : l.u == '%' ? l.v * 3.3 : l.v; }

static void applied(Level *v, const Style_ *s)
{
	double em = v->l.size / 2.0;
	if (s->has & S_SIZE) {
		double z = s->size.u == 'e' ? s->size.v * em : s->size.u == '%' ? s->size.v * em / 100 : s->size.v * book_size / 12;
		v->l.size = (uint16_t)lround(fmin(fmax(z, 5), 90) * 2), em = v->l.size / 2.0;
	}
	if (s->has & S_BOLD) v->l.flags = (uint16_t)(s->bold ? v->l.flags | L_BOLD : v->l.flags & ~L_BOLD);
	if (s->has & S_ITALIC) v->l.flags = (uint16_t)(s->italic ? v->l.flags | L_ITALIC : v->l.flags & ~L_ITALIC);
	if (s->has & S_UNDER) v->l.flags = (uint16_t)((v->l.flags & ~(L_UNDER | L_STRIKE)) | (s->under ? L_UNDER : 0) | (s->strike ? L_STRIKE : 0));
	if (s->has & S_VERT) v->l.flags = (uint16_t)((v->l.flags & ~(L_SUP | L_SUB)) | (s->vert == 1 ? L_SUP : s->vert == 2 ? L_SUB : 0));
	if (s->has & S_CAPS) v->l.flags = (uint16_t)(s->caps ? v->l.flags | L_SMALL : v->l.flags & ~L_SMALL);
	if (s->has & S_COLOR && s->color != AUTO_COLOR) v->l.color = s->color;
	if (s->has & S_ALIGN) v->s.align = (uint8_t)s->align;
	if (s->has & S_INDENT) v->s.first = TW(fmin(fmax(points(s->indent, em), -40), 80));
	if (v->block) {
		if (s->has & S_LEFT) v->s.left += TW(fmin(fmax(points(s->left, em), 0), 120));
		if (s->has & S_RIGHT) v->s.right += TW(fmin(fmax(points(s->right, em), 0), 120));
		if (s->has & S_BEFORE) v->s.before = TW(fmin(fmax(points(s->before, em), 0), 150));
		if (s->has & S_AFTER) v->s.after = TW(fmin(fmax(points(s->after, em), 0), 150));
		if (s->has & S_BREAK && s->breaks) breaks = 1;
	}
	if (s->has & S_HIDE && s->hide) v->hide = 1;
	if (s->has & S_LIST && s->plain) v->list = v->s.list = 0;
}

static void para_new(void)
{
	if (cur >= 0)
		return;
	Text *b = &doc->text[BODY];
	Level *v = &st[nst - 1];
	Para *p = text_push(b);
	Set s = v->s;
	if (s.list) {   /* (its bullet or number hangs, and is the first paragraph's alone) */
		s.first = -TW(18);
		for (int i = 0; i < nst; i++)
			if (st[i].s.list)
				st[i].s.list = 0, st[i].s.first = 0;
	}
	s.breaks = (uint8_t)(breaks && !tab), breaks = 0;
	p->set = doc_set(doc, &s), p->look = doc_look(doc, &v->l);
	if (tab)
		p->row = (int16_t)cell_r, p->col = (int16_t)cell_c;
	cur = b->n - 1, space_ = 1;
}

static void said(const char *s, size_t n)
{
	Level *v = &st[nst - 1];
	Buf t = {0};
	if (v->hide || (tab && cell_c < 0))
		return;
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		if (c == '\r')
			continue;
		if (!v->pre && (c == ' ' || c == '\n' || c == '\t')) {
			if (!space_ || (cur < 0 && 0))
				buf_add(&t, " ", 1);
			space_ = 1;
		} else {
			if (cur < 0)
				para_new();
			buf_add(&t, &c, 1), space_ = 0;
		}
	}
	if (t.n && cur >= 0)
		para_add(&doc->text[BODY].p[cur], t.p, (int)t.n, doc_look(doc, &v->l));
	free(t.p);
}

static void para_end(void)
{
	if (cur >= 0) {   /* (no space left at its end) */
		Para *p = &doc->text[BODY].p[cur];
		if (p->n > 1 && p->t[p->n - 1] == ' ')
			para_cut(p, p->n - 1, p->n);
	}
	cur = -1, space_ = 1;
}

static void covered(void)   /* (the columns here that a cell above reaches down to) */
{
	while (tab->c < 63 && down[tab->c]) {
		CellLook c = {.across = (uint8_t)wide_[tab->c], .down = 1, .gone = 2, .fill = AUTO_COLOR};
		down[tab->c]--, tablein_cell(tab, c), tab->c += c.across;
	}
}

static void pictured(const char *href, const char *alt)
{
	char at[1200];
	size_t n = 0;
	const char *kind;
	int w, h, pic = 0;
	path_of(at, sizeof at, here, href);
	uint8_t *d = zip_whole(&zip, at, &n);
	if (d && pic_kind(d, n, &kind, &w, &h))
		pic = doc_pic(doc, d, n, kind, w, h);
	else if (d) {   /* (as another kind) */
		Image im = {0};
		char err[200];
		unsigned char *p = NULL;
		size_t m = 0;
		if (imgio_load_mem(d, n, &im, err, sizeof err) == 0 && imgio_png(&im, &p, &m) == 0)
			w = im.w, h = im.h, pic = doc_pic(doc, p, m, "png", w, h);
		img_free(&im), free(p);
	}
	free(d);
	if (!pic) {
		if (alt && *alt)
			said(alt, strlen(alt));
		return;
	}
	double mw = doc->page.w - doc->page.left - doc->page.right - 4, mh = doc->page.h - doc->page.top - doc->page.bottom - 24, k = fmin(0.75, fmin(mw / w, mh / h));
	int alone = cur < 0 && w * k > mw * 0.4;
	Look l = st[nst - 1].l;
	if (alone) {
		Set was = st[nst - 1].s;
		st[nst - 1].s.first = st[nst - 1].s.left = st[nst - 1].s.right = 0, st[nst - 1].s.align = A_CENTER;
		para_new();
		st[nst - 1].s = was;
	} else
		para_new();
	l.pic = (uint16_t)pic, l.pw = TW(w * k), l.ph = TW(h * k);
	para_add(&doc->text[BODY].p[cur], OBJECT, 3, doc_look(doc, &l)), space_ = 0;
	if (alone)
		para_end();
}

static int one_of(const char *t, const char *list)   /* (" p div ") */
{
	char k[40];
	setf(k, sizeof k, " %s ", t);
	return strstr(list, k) != NULL;
}

static void opened(Html *h)
{
	const char *t = h->tag, *id = attr(h, "id"), *cls = attr(h, "class"), *style = attr(h, "style");
	Level *up = &st[nst - 1];
	int block = one_of(t, " p div h1 h2 h3 h4 h5 h6 blockquote ul ol li pre table tr td th section article aside header footer nav figure figcaption dl dt dd center hr address body main caption ");
	id = id ? id : !strcmp(t, "a") ? attr(h, "name") : NULL;
	if (block)
		para_end();
	if (id) {
		char k[1300];
		setf(k, sizeof k, "%s#%s", here, id);
		anchored(k, cur >= 0 ? cur : doc->text[BODY].n);
	}
	if (!strcmp(t, "br")) {
		if (cur >= 0 && !up->hide)
			para_add(&doc->text[BODY].p[cur], "\n", 1, doc_look(doc, &up->l)), space_ = 1;
		return;
	}
	if (!strcmp(t, "img") || !strcmp(t, "image")) {
		const char *src = attr(h, "src");
		src = src ? src : attr(h, "href");
		if (src && !up->hide)
			pictured(src, attr(h, "alt"));
		return;
	}
	if (!strcmp(t, "hr")) {
		Set s = up->s;
		up->s.rule = 0x808080, up->s.before = up->s.after = TW(6), up->s.first = 0;
		para_new(), para_end();
		up->s = s;
		return;
	}
	if (h->empty || one_of(t, " meta link input col source wbr ") || nst >= 127)
		return;
	Level v = *up;
	double em;
	v.block = block, v.list = v.count = 0, v.shut = 0;
	setf(v.tag, sizeof v.tag, "%s", t);
	if (block && !one_of(t, " p div section h1 h2 h3 h4 h5 h6 "))
		v.s.list = 0;
	if (one_of(t, " head script style title svg math audio video template "))
		v.hide = !one_of(t, " svg ");
	if (!strcmp(t, "th")) v.l.flags |= L_BOLD;
	if (one_of(t, " b strong dt ")) v.l.flags |= L_BOLD;
	else if (one_of(t, " i em cite dfn var ")) v.l.flags |= L_ITALIC;
	else if (one_of(t, " u ins ")) v.l.flags |= L_UNDER;
	else if (one_of(t, " s strike del ")) v.l.flags |= L_STRIKE;
	else if (!strcmp(t, "sup")) v.l.flags |= L_SUP;
	else if (!strcmp(t, "sub")) v.l.flags |= L_SUB;
	else if (!strcmp(t, "small")) v.l.size = (uint16_t)(v.l.size * 85 / 100);
	else if (!strcmp(t, "big")) v.l.size = (uint16_t)(v.l.size * 118 / 100);
	else if (one_of(t, " code tt kbd samp pre ")) {
		setf(v.l.font, sizeof v.l.font, "Liberation Mono"), v.l.size = (uint16_t)(v.l.size * 88 / 100);
		if (!strcmp(t, "pre"))
			v.pre = 1, v.s.align = A_START, v.s.first = 0, v.s.before = v.s.after = TW(6);
	} else if (t[0] == 'h' && t[1] >= '1' && t[1] <= '6' && !t[2]) {
		static const double k[] = {1.7, 1.4, 1.2, 1.08, 1, 1};
		em = book_size * k[t[1] - '1'];
		v.l.size = (uint16_t)lround(em * 2), v.l.flags |= L_BOLD, v.s.before = TW(em * 1.1), v.s.after = TW(em * 0.6), v.s.first = 0, v.s.keep = 1, v.s.align = A_START;
	} else if (!strcmp(t, "p"))
		v.s.before = v.s.after = TW(book_size * 0.5);
	else if (!strcmp(t, "blockquote"))
		v.s.left += TW(22), v.s.right += TW(22);
	else if (!strcmp(t, "center"))
		v.s.align = A_CENTER;
	else if (!strcmp(t, "dd"))
		v.s.left += TW(22);
	else if (one_of(t, " ul ol ")) {
		List l;
		list_usual(&l, *t == 'u' ? N_BULLET : N_DECIMAL);
		v.list = doc_list(doc, &l), v.s.first = 0, v.s.level = (uint8_t)(up->s.level + (one_of(up->tag, " li ") ? 1 : 0)), v.s.level = v.s.level > 8 ? 8 : v.s.level;
		if (*t == 'o') {   /* (each counts from one) */
			const char *as = attr(h, "type"), *from = attr(h, "start");
			ListLevel *lv = &l.lv[v.s.level];
			lv->kind = !as || *as == '1' ? N_DECIMAL : *as == 'a' ? N_LOWER : *as == 'A' ? N_UPPER : *as == 'i' ? N_ROMAN : N_BIG_ROMAN;
			setf(lv->text, sizeof lv->text, "%%%d.", v.s.level + 1);
			if (from)
				lv->from = atoi(from);
			l.lv[8].from = nanchor + 1000 + doc->nlist, v.list = doc_list(doc, &l);
		}
	} else if (!strcmp(t, "li")) {
		v.s.list = (uint16_t)up->list, v.s.left += TW(18), v.s.first = 0, v.s.before = v.s.after = TW(book_size * 0.15);
	} else if (!strcmp(t, "a")) {
		const char *to = attr(h, "href");
		if (to && *to) {
			char k[1300] = "@";
			if (strstr(to, "://") || !strncmp(to, "mailto:", 7))
				setf(k, sizeof k, "%s", to);
			else if (*to == '#')
				setf(k, sizeof k, "@%s%s", here, to);
			else
				path_of(k + 1, sizeof k - 1, here, to);
			v.l.link = doc_word(doc, k), v.l.color = 0x1a4fb0;
		}
	} else if (!strcmp(t, "table"))
		deep_++;
	else if (!strcmp(t, "tr") && deep_ == 1) {
		if (!tab)
			tab = tablein_new(doc->text[BODY].n), tab->line = 4, tab->color = 0x909090, tab->pad = TW(4), tab->r = -1, memset(down, 0, sizeof down);
		tab->r++, tab->c = 0, cell_c = -1;
	} else if (one_of(t, " td th ") && tab && deep_ == 1) {
		const char *a = attr(h, "colspan"), *b = attr(h, "rowspan");
		CellLook c = {.across = (uint8_t)(a ? atoi(a) < 1 ? 1 : atoi(a) > 60 ? 60 : atoi(a) : 1), .down = (uint8_t)(b ? atoi(b) < 1 ? 1 : atoi(b) > 200 ? 200 : atoi(b) : 1), .fill = AUTO_COLOR};
		covered();
		cell_r = tab->r, cell_c = tab->c;
		if (cell_c < 63 && c.down > 1)
			down[cell_c] = c.down - 1, wide_[cell_c] = c.across;
		c.down = 1;
		tablein_cell(tab, c), tab->c += c.across;
		v.s.first = v.s.left = v.s.right = v.s.before = v.s.after = 0, v.s.align = A_START;
	}
	for (int pass = 0; pass < 3; pass++)
		for (int i = 0; i < nrule; i++) {
			const Rule *r = &rule[i];
			int kind = (*r->tag != 0) + 2 * (*r->cls != 0) - 1, fits = kind == pass && (!*r->tag || !strcmp(r->tag, t));
			if (fits && *r->cls) {
				const char *c = cls;
				size_t n = strlen(r->cls);
				for (fits = 0; c && *c && !fits; c += strcspn(c, " \t\n"), c += strspn(c, " \t\n"))
					fits = !strncmp(c, r->cls, n) && (!c[n] || isspace((unsigned char)c[n]));
			}
			if (fits)
				applied(&v, &r->s);
		}
	if (style) {
		Style_ s = {0};
		declared(&s, style, style + strlen(style)), applied(&v, &s);
	}
	st[nst++] = v;
	if (one_of(t, " td th ") && tab && deep_ == 1)   /* (a cell has a paragraph, though it's empty) */
		para_new();
}

static void closed(const char *t)
{
	int i = nst - 1;
	while (i > 0 && strcmp(st[i].tag, t))
		i--;
	if (!i)
		return;
	int block = 0;
	for (int k = i; k < nst; k++) {
		block |= st[k].block;
		if (!strcmp(st[k].tag, "table") && deep_ > 0 && --deep_)
			continue;
		if (one_of(st[k].tag, " td th ") && tab && deep_ == 1)
			para_end(), cell_c = -1;
		else if (!strcmp(st[k].tag, "table") && tab) {
			para_end();
			tablein_end(doc, &doc->text[BODY], tab, (int)((doc->page.w - doc->page.left - doc->page.right) * 20)), tab = NULL;
		} else if (!strcmp(st[k].tag, "tr") && tab && deep_ == 1)
			covered();
	}
	if (block)
		para_end();
	nst = i;
}

static void web(const char *path, int first)
{
	size_t n;
	char *d = zip_whole(&zip, path, &n);
	setf(here, sizeof here, "%s", path);
	anchored(path, doc->text[BODY].n);
	if (!d)
		return;
	Html h = {.s = d, .e = d + n};
	Look l = {.size = (uint16_t)lround(book_size * 2), .color = AUTO_COLOR, .back = AUTO_COLOR};
	Set s = {.line = 276, .fill = AUTO_COLOR, .rule = AUTO_COLOR};
	setf(l.font, sizeof l.font, "%s", book_sans ? "Liberation Sans" : "Liberation Serif");
	nst = 1, st[0] = (Level){.l = l, .s = s, .block = 1}, cur = -1, space_ = 1, breaks = !first, tab = NULL, deep_ = 0, nrule = 0;
	int k, css = 0;
	while ((k = html_next(&h)) != H_END) {
		if (k == H_TEXT) {
			if (css)
				sheet(buf_str(&h.text), buf_str(&h.text) + h.text.n);
			else
				said(buf_str(&h.text), h.text.n);
		} else if (k == H_OPEN) {
			if (!strcmp(h.tag, "link") && attr(&h, "href") && attr(&h, "rel") && strcasestr(attr(&h, "rel"), "stylesheet")) {
				char at[1200];
				size_t m;
				path_of(at, sizeof at, here, attr(&h, "href"));
				char *c = zip_whole(&zip, at, &m);
				if (c)
					sheet(c, c + m);
				free(c);
			}
			css = !strcmp(h.tag, "style") && !h.empty;
			opened(&h);
		} else
			css = 0, closed(h.tag);
	}
	while (nst > 1)
		closed(st[nst - 1].tag);
	para_end();
	attrs_free(&h), free(h.text.p), free(d);
}

/* ---------- what the book says of itself ---------- */

static int item_of(const char *id)
{
	for (int i = 0; i < nitem; i++)
		if (!strcmp(item[i].id, id))
			return i;
	return -1;
}

static int package(char *err, size_t en)
{
	size_t n;
	char *d = zip_whole(&zip, "META-INF/container.xml", &n);
	Html h = {.s = d, .e = d ? d + n : d};
	int k;
	*base = 0;
	while (d && (k = html_next(&h)) != H_END)
		if (k == H_OPEN && !strcmp(h.tag, "rootfile") && attr(&h, "full-path") && !*base)
			setf(base, sizeof base, "%s", attr(&h, "full-path"));
	attrs_free(&h), free(h.text.p), free(d);
	d = *base ? zip_whole(&zip, base, &n) : NULL;
	if (!d) {
		setf(err, en, "%s", _("The file is damaged, or isn't what its name says."));
		return -1;
	}
	h = (Html){.s = d, .e = d + n};
	int in = 0;
	while ((k = html_next(&h)) != H_END) {
		if (k == H_TEXT && in)
			setf(in == 1 ? title_ : author_, 300, "%.299s", buf_str(&h.text)), in = 0;
		else if (k == H_OPEN) {
			in = !strcmp(h.tag, "title") && !*title_ ? 1 : !strcmp(h.tag, "creator") && !*author_ ? 2 : 0;
			if (!strcmp(h.tag, "item") && attr(&h, "id") && attr(&h, "href")) {
				char at[1200];
				const char *type = attr(&h, "media-type"), *p = attr(&h, "properties");
				path_of(at, sizeof at, base, attr(&h, "href"));
				item = grown(item, (size_t)(nitem + 1) * sizeof *item);
				item[nitem++] = (Item){strdup(attr(&h, "id")), strdup(at), strdup(type ? type : ""), p && strstr(p, "nav")};
			} else if (!strcmp(h.tag, "itemref") && attr(&h, "idref")) {
				int i = item_of(attr(&h, "idref"));
				if (i >= 0)
					spine = grown(spine, (size_t)(nspine + 1) * sizeof *spine), spine[nspine++] = i;
			} else if (!strcmp(h.tag, "spine") && attr(&h, "toc") && !toc)
				toc = strdup(attr(&h, "toc"));
		} else
			in = 0;
	}
	attrs_free(&h), free(h.text.p), free(d);
	d = zip_whole(&zip, "META-INF/encryption.xml", &n);
	int locked = 0;
	for (int i = 0; d && i < nspine && !locked; i++)
		locked = strstr(d, item[spine[i]].href) != NULL;
	free(d);
	if (locked)
		setf(err, en, "%s", _("This book is copy-protected: only its shop's own programs can open it."));
	else if (!nspine)
		setf(err, en, "%s", _("The file is damaged, or isn't what its name says."));
	return locked || !nspine ? -1 : 0;
}

static void let_go(void)
{
	for (int i = 0; i < nanchor; i++)
		free(anchor_[i].key);
	free(anchor_), anchor_ = NULL, nanchor = 0;
	if (doc)
		doc_free(doc), lay_free();
	doc = NULL;
}

void book_again(void)
{
	let_go();
	doc = doc_new();
	text_clear(&doc->text[BODY]);
	doc->page = (Sheet){.w = 432, .h = 612, .left = 45, .right = 45, .top = 48, .bottom = 48, .head = 24, .foot = 24};
	for (int i = 0; i < nspine; i++)
		web(item[spine[i]].href, !i);
	free(rule), rule = NULL, nrule = 0;
	body_ends(doc);
	if (nanchor)
		qsort(anchor_, (size_t)nanchor, sizeof *anchor_, by_key);
	doc->edits++;
	lay_out(doc);
}

/* ---------- as pages ---------- */

static int pages(void) { return doc ? lay.pages : 0; }
static void size(int i, double *w, double *h) { (void)i, *w = 432, *h = 612; }
static void draw(Paper *p, int i) { lay_draw(p, doc, i, -1); }

static int first_spot(int page)
{
	int a = 0, z = lay.nspot;
	while (a < z) {
		int m = (a + z) / 2;
		if (lay.spot[m].page < page)
			a = m + 1;
		else
			z = m;
	}
	return a;
}
int book_at(int page)
{
	int s = first_spot(page);
	return s < lay.nspot ? lay.spot[s].p : 0;
}
int book_page(int at)
{
	return doc && at >= 0 && at < doc->text[BODY].n ? lay.spot[lay.first[at]].page : 0;
}

int book_words_only;   /* (the letters, but not where they are: a hundred times quicker) */
static PageText *text(int page)
{
	PageText *t = calloc(1, sizeof *t);
	Buf b = {0};
	int cg = 0;
	if (!t)
		abort();
	for (int i = first_spot(page); i < lay.nspot && lay.spot[i].page == page; i++) {
		const Spot *s = &lay.spot[i];
		if (s->copy)
			continue;
		const Para *p = &doc->text[BODY].p[s->p];
		const Laid *l = p->laid;
		const Line *q = &l->line[s->line];
		for (int a = q->from; a < q->to;) {
			int z = a + 1;
			while (z < q->to && ((unsigned char)p->t[z] & 0xc0) == 0x80)
				z++;
			if (strncmp(p->t + a, OBJECT, 3)) {
				float x = book_words_only ? 0 : line_x(doc, p, l, s->line, a), e = book_words_only ? 0 : z < q->to ? line_x(doc, p, l, s->line, z) : q->w > x ? q->w : x;
				if (t->n + 2 > cg)
					t->g = grown(t->g, (size_t)(cg = cg * 2 + 512) * sizeof *t->g);
				t->g[t->n++] = (Letter){(int)b.n, s->x + (x < e ? x : e), s->y, fabsf(e - x), q->h};
				buf_add(&b, p->t[a] == '\n' ? " " : p->t + a, (size_t)(z - a));
			}
			a = z;
		}
		if (s->line == l->nline - 1 && t->n) {
			if (t->n + 2 > cg)
				t->g = grown(t->g, (size_t)(cg = cg * 2 + 512) * sizeof *t->g);
			Letter g = t->g[t->n - 1];
			t->g[t->n++] = (Letter){(int)b.n, g.x + g.w, g.y, 0, g.h}, buf_add(&b, "\n", 1);
		}
	}
	buf_add(&b, "", 1);
	t->t = b.p;
	return t;
}

Link *book_links(int page, int *n)
{
	Link *k = NULL;
	*n = 0;
	for (int i = first_spot(page); i < lay.nspot && lay.spot[i].page == page; i++) {
		const Spot *s = &lay.spot[i];
		const Laid *l = doc->text[BODY].p[s->p].laid;
		const Line *q = &l->line[s->line];
		for (int j = q->piece; j < q->piece + q->npiece; j++) {
			const Piece *c = &l->piece[j];
			uint32_t w = doc->look[c->look].link;
			if (!w)
				continue;
			const char *to = doc->word[w];
			Link o = {.at = {s->x + c->x, s->y, c->w, q->h}, .page = -1};
			if (*to == '@') {
				int p = para_of(to + 1);
				if (p < 0 || p >= doc->text[BODY].n)
					continue;
				o.page = book_page(p), o.y = lay.spot[lay.first[p]].y;
			} else
				o.uri = strdup(to);
			k = grown(k, (size_t)(*n + 1) * sizeof *k), k[(*n)++] = o;
		}
	}
	return k;
}

Entry_ *book_contents(int *n)
{
	Entry_ *l = NULL;
	int nav = -1, old = toc ? item_of(toc) : -1;
	*n = 0;
	for (int i = 0; i < nitem; i++) {
		if (item[i].nav)
			nav = i;
		if (old < 0 && !strcmp(item[i].type, "application/x-dtbncx+xml"))
			old = i;
	}
	int from = nav >= 0 ? nav : old;
	size_t m;
	char *d = from >= 0 ? zip_whole(&zip, item[from].href, &m) : NULL;
	Html h = {.s = d, .e = d ? d + m : d};
	int k, deep = -1, in = 0, on = nav < 0, say = 0;
	Buf t = {0};
	char to[1200] = "";
	while (d && (k = html_next(&h)) != H_END && *n < 20000) {
		const char *g = h.tag;
		if (nav >= 0) {   /* (lists in a <nav>: the first is the contents) */
			if (k == H_OPEN && !strcmp(g, "nav"))
				on = !attr(&h, "type") || strstr(attr(&h, "type"), "toc") != NULL;
			else if (k == H_CLOSE && !strcmp(g, "nav"))
				on = 0;
			else if (on && k == H_OPEN && !strcmp(g, "ol"))
				deep++;
			else if (on && k == H_CLOSE && !strcmp(g, "ol"))
				deep--;
			else if (on && k == H_OPEN && !strcmp(g, "a") && attr(&h, "href"))
				path_of(to, sizeof to, item[from].href, attr(&h, "href")), in = 1, t.n = 0;
			else if (in && k == H_TEXT)
				buf_add(&t, buf_str(&h.text), h.text.n);
			else if (in && k == H_CLOSE && !strcmp(g, "a"))
				say = 1;
		} else if (k == H_OPEN && !strcmp(g, "navpoint"))
			deep++;
		else if (k == H_CLOSE && !strcmp(g, "navpoint"))
			deep--;
		else if (k == H_OPEN && !strcmp(g, "text"))
			in = 1, t.n = 0;
		else if (k == H_CLOSE && !strcmp(g, "text"))
			in = 0;
		else if (in && k == H_TEXT)
			buf_add(&t, buf_str(&h.text), h.text.n);
		else if (k == H_OPEN && !strcmp(g, "content") && attr(&h, "src") && deep >= 0)
			path_of(to, sizeof to, item[from].href, attr(&h, "src")), say = 1;
		if (say) {
			int p = para_of(to);
			Buf c = {0};
			for (size_t i = 0; i < t.n; i++)
				if (!isspace((unsigned char)t.p[i]))
					buf_add(&c, t.p + i, 1);
				else if (c.n && c.p[c.n - 1] != ' ')
					buf_add(&c, " ", 1);
			if (c.n && p >= 0 && p < doc->text[BODY].n)
				l = grown(l, (size_t)(*n + 1) * sizeof *l), l[(*n)++] = (Entry_){.title = strndup(c.p, c.n), .level = deep < 0 ? 0 : deep, .page = book_page(p), .y = lay.spot[lay.first[p]].y};
			free(c.p), say = in = 0;
		}
	}
	attrs_free(&h), free(h.text.p), free(t.p), free(d);
	return l;
}

const char *book_title(void) { return title_; }
const char *book_author(void) { return author_; }

static void close_(void)
{
	let_go();
	for (int i = 0; i < nitem; i++)
		free(item[i].id), free(item[i].href), free(item[i].type);
	free(item), free(spine), free(toc);
	item = NULL, spine = NULL, toc = NULL, nitem = nspine = 0;
	if (open_)
		zip_close(&zip);
	open_ = 0, *title_ = *author_ = 0;
}

static const Source book = {SRC_BOOK, pages, size, NULL, text, draw, close_};

const Source *book_open(const char *path, char *err, size_t n)
{
	close_();
	if (zip_open(&zip, path) != 0) {
		setf(err, n, "%s", _("The file is damaged, or isn't what its name says."));
		return NULL;
	}
	open_ = 1;
	if (package(err, n) != 0) {
		close_();
		return NULL;
	}
	book_again();
	return &book;
}
