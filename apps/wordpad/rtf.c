/* deskpad-wordpad: the files. Rich Text Format, as much of it as the document has: fonts, sizes, bold, italic,
 * underline, colours, paragraphs to the left, the middle and the right, bullets. What else a file from another
 * program has (pictures, tables, headers) is passed over; its text is kept. And plain text, as UTF-8. */
#define _GNU_SOURCE
#include "wordpad.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int utf8_put(uint32_t c, char *out)
{
	if (c < 0x80)
		return out[0] = (char)c, 1;
	if (c < 0x800)
		return out[0] = (char)(0xc0 | c >> 6), out[1] = (char)(0x80 | (c & 0x3f)), 2;
	if (c < 0x10000)
		return out[0] = (char)(0xe0 | c >> 12), out[1] = (char)(0x80 | (c >> 6 & 0x3f)), out[2] = (char)(0x80 | (c & 0x3f)), 3;
	out[0] = (char)(0xf0 | c >> 18), out[1] = (char)(0x80 | (c >> 12 & 0x3f));
	out[2] = (char)(0x80 | (c >> 6 & 0x3f)), out[3] = (char)(0x80 | (c & 0x3f));
	return 4;
}

/* the character at *p (which moves past it): U+FFFD for bytes that aren't one, or aren't one a document holds */
uint32_t utf8_get(const unsigned char **p, const unsigned char *e)
{
	uint32_t c = *(*p)++;
	int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
	if (!more)
		return c < 0x80 && c ? c : 0xfffd;
	c &= 0x3fu >> more;
	for (; more && *p < e && (**p & 0xc0) == 0x80; more--)
		c = c << 6 | (*(*p)++ & 0x3f);
	return more || c < 0x80 || c > 0x10ffff || (c >= 0xd800 && c < 0xe000) ? 0xfffd : c;
}

static char *slurp(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	long size = ftell(f);
	rewind(f);
	char *t = size >= 0 && size < (64L << 20) ? malloc((size_t)size + 1) : NULL;
	if (t && fread(t, 1, (size_t)size, f) != (size_t)size) {
		free(t);
		t = NULL;
	}
	fclose(f);
	if (t)
		t[size] = 0, *len = (size_t)size;
	return t;
}

/* what's being read, gathered here and put into the document at the end */
typedef struct { Ch *ch; int n, cap; } Out;

static void out_ch(Out *o, uint32_t cp, int style, int para)
{
	if (o->n == o->cap) {
		o->cap = o->cap ? o->cap * 2 : 1024;
		o->ch = realloc(o->ch, (size_t)o->cap * sizeof *o->ch);
		if (!o->ch)
			abort();
	}
	if (!cp || cp > 0x10ffff || (cp >= 0xd800 && cp < 0xe000))   /* (not a character: shown as one that isn't) */
		cp = 0xfffd;
	o->ch[o->n++] = (Ch){cp, (uint16_t)style, (uint8_t)para};
}

/* the document becomes what was read (its last new line seen to) */
static void out_done(Doc *d, Out *o, int style, int para)
{
	if (o->n && o->ch[o->n - 1].cp == '\n')   /* (files end their last paragraph: ours is ended by itself) */
		o->n--;
	out_ch(o, '\n', o->n ? o->ch[o->n - 1].style : style, para);
	free(d->ch);
	d->ch = o->ch, d->n = o->n, d->cap = o->cap;
	doc_forget_undo(d);
	d->changed = 0;
}

int txt_load(Doc *d, const char *path)
{
	size_t len;
	char *t = slurp(path, &len);
	if (!t)
		return -1;
	Style mono = {"Liberation Mono", 10, 0, 0};
	int st = doc_style(d, &mono);
	Out o = {0};
	for (const unsigned char *p = (const unsigned char *)t, *e = p + len; p < e;) {
		uint32_t c = utf8_get(&p, e);
		if (c != '\r')
			out_ch(&o, c, st, P_LEFT);
	}
	free(t);
	out_done(d, &o, st, P_LEFT);
	return 0;
}

int txt_save(const Doc *d, const char *path)
{
	FILE *f = fopen(path, "wb");
	if (!f)
		return -1;
	for (int i = 0; i < d->n - 1; i++) {
		char u[4];
		fwrite(u, 1, (size_t)utf8_put(d->ch[i].cp, u), f);
	}
	int bad = ferror(f);
	return fclose(f) == 0 && !bad ? 0 : -1;
}

/* ----- writing ----- */

int rtf_save(const Doc *d, const char *path)
{
	FILE *f = fopen(path, "wb");
	if (!f)
		return -1;
	/* the fonts and the colours the document uses, each once, numbered */
	int *font_of = calloc((size_t)d->nstyles, sizeof *font_of), *col_of = calloc((size_t)d->nstyles, sizeof *col_of);
	if (!font_of || !col_of)
		abort();
	/* (each style compared with the first of each font and colour only: there are few of those) */
	int *first = malloc((size_t)d->nstyles * sizeof *first), nfirst = 0;
	if (!first)
		abort();
	fputs("{\\rtf1\\ansi\\ansicpg1252\\deff0{\\fonttbl", f);
	for (int i = 0; i < d->nstyles; i++) {
		int k;
		for (k = 0; k < nfirst && strcmp(d->styles[first[k]].family, d->styles[i].family); k++)
			;
		font_of[i] = k;
		if (k < nfirst)
			continue;
		first[nfirst++] = i;
		fprintf(f, "{\\f%d\\fnil ", k);
		for (const char *c = d->styles[i].family; *c; c++)   /* (\\ { } escaped; a ; would end it) */
			if (*c != ';')
				fprintf(f, "%s%c", strchr("\\{}", *c) ? "\\" : "", *c);
		fputs(";}", f);
	}
	fputs("}{\\colortbl ;", f);
	nfirst = 0;
	for (int i = 0; i < d->nstyles; i++) {
		int k;
		for (k = 0; k < nfirst && d->styles[first[k]].color != d->styles[i].color; k++)
			;
		col_of[i] = k + 1;
		if (k < nfirst)
			continue;
		first[nfirst++] = i;
		fprintf(f, "\\red%u\\green%u\\blue%u;", d->styles[i].color >> 16 & 255, d->styles[i].color >> 8 & 255,
		        d->styles[i].color & 255);
	}
	fputs("}\n", f);
	int start = 1, style = -1;
	for (int i = 0; i < d->n; i++) {
		const Ch *c = &d->ch[i];
		if (start) {   /* a paragraph begins: how it's set (its new line, further on, says) */
			int e = i;
			while (d->ch[e].cp != '\n')
				e++;
			int para = d->ch[e].para;
			fputs("\\pard", f);
			if (para & P_BULLET)
				fputs("{\\pntext\\'B7\\tab}{\\*\\pn\\pnlvlblt\\pnindent360{\\pntxtb\\'B7}}\\fi-360\\li360", f);
			fputs((para & P_ALIGN) == P_CENTER ? "\\qc" : (para & P_ALIGN) == P_RIGHT ? "\\qr" : "", f);
			start = 0, style = -1;
		}
		if (c->cp == '\n') {
			if (i < d->n - 1)
				fputs("\\par\n", f);
			start = 1;
			continue;
		}
		if (c->style != style) {
			const Style *s = &d->styles[c->style];
			style = c->style;
			fprintf(f, "\\plain\\f%d\\fs%d%s%s%s\\cf%d ", font_of[style], s->size * 2, s->flags & S_BOLD ? "\\b" : "",
			        s->flags & S_ITALIC ? "\\i" : "", s->flags & S_UNDER ? "\\ul" : "", col_of[style]);
		}
		if (c->cp == '\\' || c->cp == '{' || c->cp == '}')
			fprintf(f, "\\%c", (int)c->cp);
		else if (c->cp == '\t')
			fputs("\\tab ", f);
		else if (c->cp < 0x80)
			fputc((int)c->cp, f);
		else if (c->cp < 0x10000)   /* (\uN: sixteen bits, signed, and a '?' for readers that can't) */
			fprintf(f, "\\u%d?", (int)(int16_t)c->cp);
		else {
			uint32_t v = c->cp - 0x10000;
			fprintf(f, "\\u%d?\\u%d?", (int)(int16_t)(0xd800 + (v >> 10)), (int)(int16_t)(0xdc00 + (v & 0x3ff)));
		}
	}
	fputs("}\n", f);
	free(font_of), free(col_of), free(first);
	int bad = ferror(f);
	return fclose(f) == 0 && !bad ? 0 : -1;
}

/* ----- reading ----- */

/* Windows' Western characters 0x80 to 0x9f, which aren't Latin-1's */
static const uint16_t cp1252[32] = {0x20ac, 0x81,   0x201a, 0x192,  0x201e, 0x2026, 0x2020, 0x2021, 0x2c6,  0x2030, 0x160,
                                    0x2039, 0x152,  0x8d,   0x17d,  0x8f,   0x90,   0x2018, 0x2019, 0x201c, 0x201d, 0x2022,
                                    0x2013, 0x2014, 0x2dc,  0x2122, 0x161,  0x203a, 0x153,  0x9d,   0x17e,  0x178};

enum { MAX_FONTS = 256, MAX_COLORS = 256, MAX_DEPTH = 96 };
enum { D_TEXT, D_SKIP, D_FONTS, D_COLORS };

typedef struct {
	int font, half_points, color, dest, uc;
	unsigned flags;
} State;

int rtf_load(Doc *d, const char *path)
{
	size_t len;
	char *t = slurp(path, &len);
	if (!t)
		return -1;
	if (len < 5 || strncmp(t, "{\\rtf", 5)) {
		free(t);
		return -1;
	}
	static char fonts[MAX_FONTS][64];
	static int font_no[MAX_FONTS];
	uint32_t colors[MAX_COLORS] = {0};
	int nfonts = 0, ncolors = 0, deff = 0;
	State st[MAX_DEPTH], *s = st;
	*s = (State){.font = -1, .half_points = 24, .uc = 1};
	int para = P_LEFT, depth = 0, skip_chars = 0, cur_red = 0, cur_green = 0, cur_blue = 0, cur_font = -1;
	uint32_t high = 0;   /* (the first half of a character sent as two \u) */
	char fname[64] = "";
	Out o = {0};
	int style = 0, style_stale = 1;
#define STYLE() \
	do { \
		if (style_stale) { \
			int pt = s->half_points / 2; \
			Style y = {"Liberation Serif", pt < 1 ? 12 : pt > 400 ? 400 : pt, s->flags, \
			           s->color > 0 && s->color < ncolors ? colors[s->color] : 0}; \
			int want = s->font >= 0 ? s->font : deff; \
			for (int k = 0; k < nfonts; k++) \
				if (font_no[k] == want) \
					snprintf(y.family, sizeof y.family, "%.63s", fonts[k]); \
			style = doc_style(d, &y); \
			style_stale = 0; \
		} \
	} while (0)
/* (a font's entry ends, at its ';' or its '}': the name gathered is that font's) */
#define FONT_DONE() \
	do { \
		char *name = fname; \
		while (*name == ' ') \
			name++; \
		if (*name && nfonts < MAX_FONTS && cur_font >= 0) { \
			snprintf(fonts[nfonts], sizeof fonts[0], "%s", name); \
			font_no[nfonts++] = cur_font; \
		} \
		*fname = 0; \
	} while (0)
#define TEXT(c) \
	do { \
		if (skip_chars) \
			skip_chars--; \
		else if (s->dest == D_TEXT) { \
			STYLE(); \
			out_ch(&o, (c), style, para); \
		} else if (s->dest == D_FONTS && (c) == ';') \
			FONT_DONE(); \
		else if (s->dest == D_FONTS && strlen(fname) < sizeof fname - 5) { \
			size_t at = strlen(fname); \
			fname[at + (size_t)utf8_put((c), fname + at)] = 0; \
		} \
	} while (0)
	for (const char *p = t, *e = t + len; p < e;) {
		unsigned char c = (unsigned char)*p++;
		if (c == '{') {
			if (depth < MAX_DEPTH - 1)
				s[1] = s[0], s++;
			depth++;
			skip_chars = 0;
		} else if (c == '}') {
			if (s->dest == D_FONTS)   /* (not a group inside an entry that's passed over: the name goes on after it) */
				FONT_DONE();
			if (depth <= MAX_DEPTH - 1 && s > st)
				s--;
			if (depth > 0)
				depth--;
			style_stale = 1, skip_chars = 0;
		} else if (c == '\\') {
			if (p >= e)
				break;
			if (*p == '\'') {   /* \'hh: a character by its number in the Windows code page */
				unsigned v = 0;
				int k = 1;   /* (hex digits only: no sign, no space before them) */
				for (; k <= 2 && p + k < e && isxdigit((unsigned char)p[k]); k++)
					v = v * 16 + (unsigned)(isdigit((unsigned char)p[k]) ? p[k] - '0' : (p[k] | 0x20) - 'a' + 10);
				p += k;
				uint32_t u = v >= 0x80 && v < 0xa0 ? cp1252[v - 0x80] : v;
				if (k > 1)
					TEXT(u);
			} else if (!isalpha((unsigned char)*p)) {   /* a symbol: \\ \{ \} \~ \- \_ \* */
				char sym = *p++;
				if (sym == '*')
					s->dest = D_SKIP;   /* (a part readers that don't know it are to pass over) */
				else if (sym == '~')
					TEXT(0xa0);
				else if (sym == '_')
					TEXT('-');
				else if (sym == '\\' || sym == '{' || sym == '}')
					TEXT((uint32_t)sym);
				else if (sym == '\n' || sym == '\r')
					TEXT('\n');
			} else {
				char word[32];
				int n = 0, num = 0, has = 0, neg = 0;
				while (p < e && isalpha((unsigned char)*p)) {
					if (n < 31)
						word[n++] = *p;
					p++;
				}
				word[n] = 0;
				if (p < e && *p == '-')
					neg = 1, p++;
				while (p < e && isdigit((unsigned char)*p))
					num = num < 100000000 ? num * 10 + (*p - '0') : num, has = 1, p++;
				if (neg)
					num = -num;
				if (p < e && *p == ' ')
					p++;
#define W(x) (!strcmp(word, x))
				if (W("pnlvlblt") || W("ls"))   /* (seen even inside what's passed over: the paragraph is a list's) */
					para |= P_BULLET;
				if (s->dest == D_SKIP)
					continue;
				if (W("fonttbl"))
					s->dest = D_FONTS;
				else if (W("colortbl"))
					s->dest = D_COLORS, ncolors = 0, cur_red = cur_green = cur_blue = 0;
				else if (W("stylesheet") || W("info") || W("pict") || W("object") || W("header") || W("footer") ||
				         W("headerl") || W("headerr") || W("headerf") || W("footerl") || W("footerr") || W("footerf") ||
				         W("footnote") || W("fldinst") || W("pntext") || W("listtext") || W("nonshppict") || W("shppict") ||
				         W("themedata") || W("colorschememapping") || W("datastore") || W("generator") || W("xe") || W("tc"))
					s->dest = D_SKIP;
				else if (W("deff"))
					deff = num;
				else if (W("f")) {
					if (s->dest == D_FONTS)
						cur_font = num;
					else
						s->font = num, style_stale = 1;
				} else if (s->dest == D_COLORS) {
					if (W("red"))
						cur_red = num;
					else if (W("green"))
						cur_green = num;
					else if (W("blue"))
						cur_blue = num;
				} else if (W("fs"))
					s->half_points = num, style_stale = 1;
				else if (W("b"))
					s->flags = has && !num ? s->flags & ~(unsigned)S_BOLD : s->flags | S_BOLD, style_stale = 1;
				else if (W("i"))
					s->flags = has && !num ? s->flags & ~(unsigned)S_ITALIC : s->flags | S_ITALIC, style_stale = 1;
				else if (W("ul"))
					s->flags = has && !num ? s->flags & ~(unsigned)S_UNDER : s->flags | S_UNDER, style_stale = 1;
				else if (W("ulnone"))
					s->flags &= ~(unsigned)S_UNDER, style_stale = 1;
				else if (W("cf"))
					s->color = num, style_stale = 1;
				else if (W("plain"))
					s->font = -1, s->half_points = 24, s->flags = 0, s->color = 0, style_stale = 1;
				else if (W("pard"))
					para = P_LEFT;
				else if (W("ql") || W("qj"))
					para = (para & ~P_ALIGN) | P_LEFT;
				else if (W("qc"))
					para = (para & ~P_ALIGN) | P_CENTER;
				else if (W("qr"))
					para = (para & ~P_ALIGN) | P_RIGHT;
				else if (W("par") || W("line") || W("sect") || W("page") || W("row")) {
					if (s->dest == D_TEXT) {
						STYLE();
						out_ch(&o, '\n', style, para);   /* (the next is set the same, until \pard says otherwise) */
					}
				} else if (W("tab") || W("cell"))   /* (a table's text is kept: its cells a tab apart, a row a line) */
					TEXT('\t');
				else if (W("uc"))
					s->uc = num < 0 ? 0 : num > 10 ? 10 : num;   /* (a negative one would never be done skipping) */
				else if (W("u")) {
					uint32_t u = (uint32_t)(uint16_t)num;
					if (u >= 0xd800 && u < 0xdc00)
						high = u;
					else {
						if (u >= 0xdc00 && u < 0xe000 && high)
							u = 0x10000 + ((high - 0xd800) << 10) + (u - 0xdc00);
						high = 0;
						TEXT(u);
					}
					skip_chars = s->uc;   /* (what follows for readers that can't: passed over) */
				} else if (W("emdash"))
					TEXT(0x2014);
				else if (W("endash"))
					TEXT(0x2013);
				else if (W("lquote"))
					TEXT(0x2018);
				else if (W("rquote"))
					TEXT(0x2019);
				else if (W("ldblquote"))
					TEXT(0x201c);
				else if (W("rdblquote"))
					TEXT(0x201d);
				else if (W("bullet"))
					TEXT(0x2022);
#undef W
			}
		} else if (c == '\r' || c == '\n') {
			/* (a file's own line ends mean nothing) */
		} else if (s->dest == D_COLORS) {
			if (c == ';' && ncolors < MAX_COLORS) {
				colors[ncolors++] = (uint32_t)((cur_red & 255) << 16 | (cur_green & 255) << 8 | (cur_blue & 255));
				cur_red = cur_green = cur_blue = 0;
			}
		} else
			TEXT(c >= 0x80 && c < 0xa0 ? cp1252[c - 0x80] : c);
	}
#undef TEXT
#undef FONT_DONE
	STYLE();
#undef STYLE
	free(t);
	out_done(d, &o, style, para);
	return 0;
}
