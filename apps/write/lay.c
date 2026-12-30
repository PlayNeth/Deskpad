/* Pages made of the document (lay.h): paragraphs into lines, lines into pages, tables a row at a time. */
#include "../../common/i18n.h"
#include "../show/art.h"
#include "lay.h"
#include "kept.h"
#include "util.h"

#include <fribidi.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wctype.h>

Layout lay;
static char file_name[256], doc_title[256];
static int names;                        /* (goes up when they change) */

void lay_fields(const char *file, const char *title)
{
	snprintf(file_name, sizeof file_name, "%s", file), snprintf(doc_title, sizeof doc_title, "%s", title);
	lay.edits = -1, names++;
}

/* ---------- letters ---------- */

void look_face(const Look *l, Face **f, double *size, double *rise)
{
	double sz = l->size / 2.0;
	*f = face_of(l->font, l->flags & L_BOLD, l->flags & L_ITALIC);
	*rise = l->flags & L_SUP ? sz * 0.34 : l->flags & L_SUB ? -sz * 0.14 : 0;
	*size = l->flags & (L_SUP | L_SUB) ? sz * 0.62 : sz;
}

int look_text(const Look *l, const char *s, int n, char *out, size_t max)
{
	int k = 0, len;
	if (!(l->flags & (L_CAPS | L_SMALL)))
		return -1;
	for (int i = 0; i < n && (size_t)k + 5 < max; i += len)
		k += utf8_put((uint32_t)towupper((wint_t)utf8_get(s + i, n - i, &len)), out + k);
	return k;
}

static int is_small(const Look *l, const char *s, int n)   /* (small capitals: the ones that were small letters) */
{
	int len;
	return l->flags & L_SMALL && n > 0 && iswlower((wint_t)utf8_get(s, n, &len));
}

float look_width(const Look *l, const char *s, int n)
{
	Face *f;
	double size, rise;
	char up[1024];
	look_face(l, &f, &size, &rise);
	if (is_small(l, s, n))
		size *= 0.8;
	int k = look_text(l, s, n, up, sizeof up);
	return (float)(k < 0 ? face_width(f, size, s, n) : face_width(f, size, up, k));
}

int field_text(const Doc *d, int kind, int page, char *out, size_t n)
{
	time_t t = time(NULL);
	(void)d;
	*out = 0;
	switch (kind) {
	case FIELD_PAGE: return snprintf(out, n, "%d", page + 1);
	case FIELD_PAGES: return snprintf(out, n, "%d", lay.pages ? lay.pages : 1);
	case FIELD_DATE: return (int)strftime(out, n, "%x", localtime(&t));
	case FIELD_TIME: return (int)strftime(out, n, "%H:%M", localtime(&t));
	case FIELD_FILE: return snprintf(out, n, "%s", file_name);
	case FIELD_TITLE: return snprintf(out, n, "%s", *d->title ? d->title : doc_title);
	default: return 0;
	}
}

static int said(const Doc *d, const Look *l, int page, char *out, size_t n);

/* ---------- lists ---------- */

static void number(int kind, int v, char *out, size_t n)
{
	static const struct { int v; const char *t; } rom[] = {{1000, "m"}, {900, "cm"}, {500, "d"}, {400, "cd"}, {100, "c"}, {90, "xc"}, {50, "l"}, {40, "xl"}, {10, "x"}, {9, "ix"}, {5, "v"}, {4, "iv"}, {1, "i"}};
	size_t k = 0;
	if ((kind == N_LOWER || kind == N_UPPER) && v > 0) {   /* (a to z, then aa, bb) */
		for (int i = 0; i <= (v - 1) / 26 && k + 1 < n; i++)
			out[k++] = (char)((kind == N_LOWER ? 'a' : 'A') + (v - 1) % 26);
		out[k] = 0;
	} else if ((kind == N_ROMAN || kind == N_BIG_ROMAN) && v > 0 && v < 4000) {
		*out = 0;
		for (size_t i = 0; i < sizeof rom / sizeof *rom; i++)
			for (; v >= rom[i].v && k + 3 < n; v -= rom[i].v)
				k += (size_t)snprintf(out + k, n - k, "%s", rom[i].t);
		for (char *p = out; kind == N_BIG_ROMAN && *p; p++)
			*p = (char)(*p - 32);
	} else
		snprintf(out, n, "%d", v);
}

/* what stands for a character that's worked out: a note's number too */
static int said(const Doc *d, const Look *l, int page, char *out, size_t n)
{
	if (l->field == FIELD_SUM) {
		const char *t = l->kept && l->kept <= d->nkept ? d->kept[l->kept - 1]->say : "";
		int at = 0, most = 90;   /* (what it says is for reading; a long one isn't broken, and mustn't run off the page) */
		for (int len; t[at] && most; at += len, most--)
			(void)utf8_get(t + at, (int)strlen(t + at), &len);
		text_whole(out, n, t, (size_t)at);
		if (t[at] && strlen(out) + 4 < n)
			strcat(out, "…");
		return (int)strlen(out);
	}
	if (l->field < FIELD_KINDS)
		return field_text(d, l->field, page, out, n);
	const Footnote *o = l->note && l->note <= d->nnote ? &d->note[l->note - 1] : NULL;
	*out = 0;
	if (o && *o->own)
		snprintf(out, n, "%s", o->own);
	else if (o)
		number(d->notes[o->end], o->no, out, n);
	return (int)strlen(out);
}

/* the notes numbered, in the order their numbers come in the body */
static void notes_count(Doc *d)
{
	int n[2] = {0}, new = 0;
	for (int i = 0; i < d->nnote; i++)
		d->note[i].there = 0;
	for (int i = 0; i < d->text[BODY].n && d->nnote; i++)
		for (int r = 0; r < d->text[BODY].p[i].nrun; r++) {
			const Look *l = &d->look[d->text[BODY].p[i].run[r].look];
			Footnote *o = l->field == FIELD_NOTE && l->note && l->note <= d->nnote ? &d->note[l->note - 1] : NULL;
			if (!o || o->there)
				continue;
			int no = *o->own ? 0 : ++n[o->end];
			new |= no != o->no, o->no = no, o->there = 1;
		}
	names += new;
}

void list_label(const Doc *d, const Set *s, const int *count, char *out, size_t n)
{
	const ListLevel *lv = d->list[s->list - 1].lv, *v = &lv[s->level];
	size_t k = 0;
	*out = 0;
	if (v->kind == N_NOTHING)
		return;
	for (const char *p = v->text; *p && k + 16 < n; p++)
		if (*p == '%' && p[1] >= '1' && p[1] <= '9' && v->kind != N_BULLET) {
			int i = *++p - '1';
			number(lv[i].kind == N_BULLET || lv[i].kind == N_NOTHING ? N_DECIMAL : lv[i].kind, count[i], out + k, n - k);
			k += strlen(out + k);
		} else
			out[k++] = *p, out[k] = 0;
}

/* ---------- a paragraph into lines ---------- */

typedef struct { int from, to; float w; uint16_t look; uint8_t kind, level, brk; } Bit;
static Bit *atom;
static int natom, catom;
static Line *lines;
static int nlines, clines;
static Piece *piece;
static int npiece, cpiece;
static uint8_t *level;
static int clevel;
/* the shapes in the paragraph being laid that are in its lines, and how big each is: found before it's begun, for what's written in
 * them is laid out too */
typedef struct { int drawn; float w, h; } Sized;
static const Sized *sized;
static int nsized;
static int writing;                      /* (what's being laid is what's written in a shape: how deep) */

static const Sized *size_of(const Look *l)   /* (NULL: it takes no room there) */
{
	for (int i = 0; l->drawn && i < nsized; i++)
		if (sized[i].drawn == l->drawn)
			return &sized[i];
	return NULL;
}

static Bit *atom_push(void)
{
	if (natom == catom)
		atom = grown(atom, (size_t)(catom = catom ? catom * 2 : 256) * sizeof *atom);
	return &atom[natom++];
}

static Piece *piece_push(void)
{
	if (npiece == cpiece)
		piece = grown(piece, (size_t)(cpiece = cpiece ? cpiece * 2 : 256) * sizeof *piece);
	return &piece[npiece++];
}

/* each byte's level (0: left to right); returns the paragraph's own */
static int levels(const Para *p, int rtl)
{
	int any = rtl;
	for (int i = 0; i < p->n && !any; i++)
		any = (unsigned char)p->t[i] >= 0xd6 && ((unsigned char)p->t[i] < 0xe0 || ((unsigned char)p->t[i] == 0xef && (unsigned char)p->t[i + 1] >= 0xac && (unsigned char)p->t[i + 1] < 0xbc) || (unsigned char)p->t[i] == 0xe0);
	if (p->n + 1 > clevel)
		level = grown(level, (size_t)(clevel = p->n * 2 + 64));
	memset(level, 0, (size_t)p->n + 1);
	if (!any)
		return 0;
	FriBidiChar *cp = malloc((size_t)(p->n + 1) * sizeof *cp);
	FriBidiCharType *ty = malloc((size_t)(p->n + 1) * sizeof *ty);
	FriBidiBracketType *br = malloc((size_t)(p->n + 1) * sizeof *br);
	FriBidiLevel *lv = malloc((size_t)(p->n + 1) * sizeof *lv);
	FriBidiParType base = rtl ? FRIBIDI_PAR_RTL : FRIBIDI_PAR_LTR;
	int n = 0, len;
	if (cp && ty && br && lv) {
		for (int i = 0; i < p->n; i += len)
			cp[n++] = utf8_get(p->t + i, p->n - i, &len);
		fribidi_get_bidi_types(cp, n, ty), fribidi_get_bracket_types(cp, n, ty, br);
		if (fribidi_get_par_embedding_levels_ex(ty, br, n, &base, lv))
			for (int i = 0, k = 0; i < p->n; i += len, k++) {
				(void)utf8_get(p->t + i, p->n - i, &len);
				memset(level + i, lv[k] < 0 ? 0 : lv[k], (size_t)len);
			}
	}
	free(cp), free(ty), free(br), free(lv);
	return rtl;
}

static void atoms(const Doc *d, const Para *p, int page, int *fields)
{
	int run = 0;
	natom = 0;
	for (int i = 0; i < p->n;) {
		while (run < p->nrun - 1 && p->run[run].end <= i)
			run++;
		uint16_t lk = p->nrun ? p->run[run].look : p->look;
		const Look *l = &d->look[lk];
		int end = p->nrun ? p->run[run].end : p->n, k = i, len;
		Bit a = {.from = i, .look = lk, .level = level[i]};
		if (p->t[i] == '\t' || p->t[i] == '\n')
			a.kind = P_TAB, k++, a.brk = p->t[i] == '\n' ? 2 : 1;
		else if (p->t[i] == ' ') {
			a.kind = P_SPACE, a.brk = 1;
			while (k < end && p->t[k] == ' ' && level[k] == level[i])
				k++;
			a.w = look_width(l, p->t + i, k - i);
		} else if ((l->pic || l->field || l->drawn) && !strncmp(p->t + i, OBJECT, 3)) {
			char t[1024];
			const Sized *z = size_of(l);
			a.kind = P_OBJECT, k += 3;
			if (l->field) {
				*fields = 1;
				a.w = look_width(l, t, said(d, l, page, t, sizeof t));
			} else if (l->pic || z)
				a.w = z ? z->w : (float)l->pw / 20, a.brk = 1;
		} else {
			uint32_t c = 0, was = 0;
			int small = is_small(l, p->t + i, p->n - i);
			for (; k < end && k - i < 900; k += len, was = c) {
				if (p->t[k] == ' ' || p->t[k] == '\t' || p->t[k] == '\n' || level[k] != level[i])
					break;
				c = utf8_get(p->t + k, p->n - k, &len);
				if (k > i && ((l->pic || l->field || l->drawn) || (l->flags & L_SMALL && is_small(l, p->t + k, p->n - k) != small)))
					break;
				if (k > i && ((was == '-' && c != '-' && (c < '0' || c > '9')) || was == 0x2013 || was == 0x2014 || was == 0xad || was == 0x200b || font_break_between(was, c))) {
					a.brk = 1;
					break;
				}
			}
			a.w = look_width(l, p->t + i, k - i);
			if (!a.brk && k < p->n && k == end) {   /* (another look goes on from here: broken there only where one look would be) */
				uint32_t next = utf8_get(p->t + k, p->n - k, &len);
				a.brk = c == '-' || font_break_between(c, next);
			}
		}
		a.to = k, i = k;
		*atom_push() = a;
	}
}

static void measure(const Doc *d, const Look *l, float *asc, float *desc, float *full)
{
	Face *f;
	double size, rise;
	(void)d;
	look_face(l, &f, &size, &rise);
	size = l->size / 2.0;
	double a = face_ascent(f, size), h = face_height(f, size), ln = face_line(f, size);
	ln = ln < h ? h : ln;
	*asc = *asc > (float)a ? *asc : (float)a;
	*desc = *desc > (float)(h - a) ? *desc : (float)(h - a);
	*full = *full > (float)(ln - h) ? *full : (float)(ln - h);
}

/* the stop a tab at x goes to (from the text's left edge) */
static float stop_of(const Set *s, float x, int *kind, int *dots)
{
	*kind = TAB_LEFT, *dots = 0;
	for (int i = 0; i < s->ntab; i++)
		if ((float)s->tab[i].at / 20 > x + 0.5f) {
			*kind = s->tab[i].kind, *dots = s->tab[i].dots;
			return (float)s->tab[i].at / 20;
		}
	if (s->first < 0 && (float)s->left / 20 > x + 0.5f)   /* (a hanging paragraph's own edge) */
		return (float)s->left / 20;
	return (floorf(x / 36 + 0.02f) + 1) * 36;
}

/* atoms a to z as a line, from x0 to x1 */
static void line_make(const Doc *d, const Para *p, const Set *s, int rtl, int a, int z, float x0, float x1, int last)
{
	Line l = {.from = a < natom ? atom[a].from : p->n, .to = z > a ? atom[z - 1].to : a < natom ? atom[a].from : p->n, .piece = npiece};
	float asc = 0, desc = 0, gap = 0, x = 0, room = x1 - x0, pic = 0;
	int e = z, spaces = 0, tabs = -1;
	while (e > a && (atom[e - 1].kind == P_SPACE || (atom[e - 1].kind == P_TAB && atom[e - 1].brk == 2)))   /* (what's at its end hangs) */
		e--;
	for (int i = a; i < z; i++) {
		const Look *k = &d->look[atom[i].look];
		const Sized *q = k->drawn && atom[i].kind == P_OBJECT ? size_of(k) : NULL;
		if (q)
			pic = q->h > pic ? q->h : pic;
		else if (k->pic && atom[i].kind == P_OBJECT)
			pic = (float)k->ph / 20 > pic ? (float)k->ph / 20 : pic;
		else
			measure(d, k, &asc, &desc, &gap);
	}
	if (z == a)
		measure(d, &d->look[p->look], &asc, &desc, &gap);
	/* tabs: each as wide as gets what follows it to its stop */
	for (int i = a; i < e; i++) {
		if (atom[i].kind == P_TAB && atom[i].brk == 1) {
			int kind, dots;
			float at = stop_of(s, x + x0, &kind, &dots) - x0, w = 0;
			if (kind != TAB_LEFT) {
				int k = i + 1;
				for (; k < e && atom[k].kind != P_TAB; k++)
					w += atom[k].w;
				if (kind == TAB_DECIMAL) {   /* (its point at the stop) */
					w = 0;
					for (k = i + 1; k < e && atom[k].kind != P_TAB; k++) {
						const char *q = memchr(p->t + atom[k].from, *i18n_radix(), (size_t)(atom[k].to - atom[k].from));
						w += q ? look_width(&d->look[atom[k].look], p->t + atom[k].from, (int)(q - p->t) - atom[k].from) : atom[k].w;
						if (q)
							break;
					}
				}
				at -= kind == TAB_CENTER ? w / 2 : w;
			}
			atom[i].w = at > x ? at - x : 0, atom[i].level = (uint8_t)(rtl != 0), atom[i].brk = (uint8_t)(dots ? 3 : 1);
			tabs = i;
		}
		x += atom[i].w;
	}
	float extra = 0, left = room - x;
	if (s->align == A_JUSTIFY && !last && left > 0) {   /* (the room left shared between its spaces, those after its last tab) */
		for (int i = tabs + 1 > a ? tabs + 1 : a; i < e; i++)
			spaces += atom[i].kind == P_SPACE ? atom[i].to - atom[i].from : 0;
		extra = spaces ? left / (float)spaces : 0;
	}
	int side = s->align == A_JUSTIFY ? A_START : s->align;
	float at = x0 + (extra > 0 || left < 0 ? 0 : side == A_CENTER ? left / 2 : (side == A_END) != rtl ? left : 0);
	if (left < 0 && rtl)
		at += left;
	/* as they're seen: runs of the higher levels turned round */
	static int *order;
	static int corder;
	int n = z - a, top = 0;
	if (n + 1 > corder)
		order = grown(order, (size_t)(corder = n * 2 + 32) * sizeof *order);
	for (int i = 0; i < n; i++) {
		if (a + i >= e)
			atom[a + i].level = (uint8_t)(rtl != 0);   /* (what hangs: at the line's end) */
		order[i] = a + i, top = atom[a + i].level > top ? atom[a + i].level : top;
	}
	for (int v = top; v > 0; v--)
		for (int i = 0; i < n; i++)
			if (atom[order[i]].level >= v) {
				int k = i;
				while (k + 1 < n && atom[order[k + 1]].level >= v)
					k++;
				for (int q = i, w = k; q < w; q++, w--) {
					int t = order[q];
					order[q] = order[w], order[w] = t;
				}
				i = k;
			}
	if (rtl)
		for (int i = e; i < z; i++)
			at -= atom[i].kind == P_SPACE ? atom[i].w : 0;
	for (int i = 0; i < n; i++) {
		const Bit *q = &atom[order[i]];
		float w = q->w + (q->kind == P_SPACE && extra > 0 && order[i] < e && order[i] > tabs ? extra * (float)(q->to - q->from) : 0);
		Piece *was = npiece > l.piece ? &piece[npiece - 1] : NULL;
		if (was && extra <= 0 && was->look == q->look && !(was->level | q->level) && was->to == q->from && was->kind <= P_SPACE && q->kind <= P_SPACE && !(d->look[q->look].flags & L_SMALL) && q->to - was->from < 900)
			was->to = q->to, was->w += w, was->kind = P_TEXT;
		else
			*piece_push() = (Piece){q->from, q->to, at, w, q->look, q->kind, q->level, q->kind == P_TAB && q->brk == 3};
		at += w;
	}
	l.npiece = npiece - l.piece;
	l.w = x;
	float text = asc + desc;
	if (s->spacing == SP_EXACT)
		l.h = (float)s->line / 20, l.asc = asc + (l.h - text) / 2;
	else {
		float h = s->spacing == SP_TIMES ? (text + gap) * (float)s->line / 240 : text + gap;
		if (s->spacing == SP_LEAST && h < (float)s->line / 20)
			h = (float)s->line / 20;
		l.asc = asc + (s->spacing == SP_LEAST ? h - text - gap : 0) + gap / 2, l.h = h;
		if (pic > l.asc)   /* (a picture stands on the line) */
			l.h += pic - l.asc, l.asc = pic;
	}
	if (nlines == clines)
		lines = grown(lines, (size_t)(clines = clines ? clines * 2 : 64) * sizeof *lines);
	lines[nlines++] = l;
}

/* ---------- round what's in the way ---------- */

/* where text doesn't go on a page: a shape that it goes round, with the room about it. p: the paragraph it's with (-1: a header's) */
typedef struct { int p, page; float x0, y0, x1, y1; uint8_t side, full, kind, below; } Zone;   /* (full: nothing beside it; kind: which pages have it (kind_of), when it's a header's;
   below: it's never in the way of what's before its paragraph) */
static Zone *zone;
static int nzone, czone;
static struct { float top, foot; } body_of[3];   /* (a page's body, within what its header and footer take: with the usual ones, the first page's, the even ones') */
static int first_own, even_own;          /* (there are such) */
static int kind_of(int page) { return !page && first_own ? 1 : page & 1 && even_own ? 2 : 0; }
static float top_of(int page) { return body_of[kind_of(page)].top; }
static float foot_all(int page) { return body_of[kind_of(page)].foot; }
static float foot_of(int page);          /* (above the notes there) */

enum { GAPS = 8 };
typedef struct { float a, z; } Gap;
static int narrow(float w, float all) { return w < (all < 144 ? all / 2 : 72); }   /* (an inch at least: as Word has it) */

static int in_way(const Zone *z, int page, float y, float h) { return (z->page == page || (z->page < 0 && kind_of(page) == z->kind)) && z->y0 < y + h - 0.05f && z->y1 > y + 0.05f; }

/* what's free between a and z of a row that tall; none: next is where the first of what's in its way ends */
static int gaps(int page, float y, float h, float a, float z, Gap *g, float *next)
{
	int n = 1, k = 0;
	float all = z - a;
	g[0] = (Gap){a, z}, *next = 1e9f;
	for (int i = 0; i < nzone; i++) {
		const Zone *q = &zone[i];
		if (!in_way(q, page, y, h) || q->x1 <= a || q->x0 >= z)
			continue;
		int left = q->side == LEFT_ONLY || (q->side == WIDER_ONLY && q->x0 - a >= z - q->x1), right = q->side == RIGHT_ONLY || (q->side == WIDER_ONLY && !left);
		float x0 = q->full || right ? a : q->x0, x1 = q->full || left ? z : q->x1;
		*next = q->y1 < *next ? q->y1 : *next;
		for (int j = n - 1; j >= 0; j--)
			if (x0 < g[j].z && x1 > g[j].a) {
				Gap was = g[j];
				g[j].z = x0;
				if (x1 < was.z && n < GAPS) {
					memmove(&g[j + 2], &g[j + 1], (size_t)(n - j - 1) * sizeof *g);
					g[j + 1] = (Gap){x1, was.z}, n++;
				}
			}
	}
	for (int j = 0; j < n; j++)
		if (g[j].z > g[j].a && !(narrow(g[j].z - g[j].a, all) && g[j].z - g[j].a < all - 0.05f))
			g[k++] = g[j];
	return k;
}

/* a paragraph that goes round something: from where on its page its lines are, h about how tall each is */
typedef struct { int on, page; float x, y, h; } Flow;
static Flow flow;                        /* (for the next one that's laid) */

/* the next of its rows: down past what leaves it no room, over to another page if it must */
static int row_at(Flow *f, float a, float z, Gap *g, float *skip, int *turn)
{
	float next;
	int n = 0;
	*skip = 0, *turn = 0;
	for (int i = 0; i < 1000 && !n; i++) {
		if (f->y + f->h > foot_of(f->page) + 0.05f && f->y > top_of(f->page) + 0.5f && !*turn)
			f->page++, f->y = top_of(f->page), *skip = 0, *turn = 1;
		if (!(n = gaps(f->page, f->y, f->h, f->x + a, f->x + z, g, &next)) && next < 1e8f)
			*skip += next - f->y, f->y = next;
	}
	for (int i = 0; i < n; i++)
		g[i].a -= f->x, g[i].z -= f->x;
	if (!n)
		g[0] = (Gap){a, z}, n = 1;
	return n;
}

static Laid *para_lay(const Doc *d, const Para *p, float width, int page, const char *label)
{
	Flow f = flow;
	Gap free_[GAPS + 1];
	int nfree = 0, in = 0, turn = 0;
	float skip = 0, tall = 0, height = 0;
	flow.on = 0;
	const Set *s = &d->set[p->set];
	int fields = 0, rtl = levels(p, s->rtl);
	Laid head = {.width = width, .page = page, .pages = lay.pages, .names = names, .rtl = rtl};
	atoms(d, p, page, &fields);
	nlines = npiece = 0;
	float lm = (float)(rtl ? s->right : s->left) / 20, rm = (float)(rtl ? s->left : s->right) / 20, x0 = lm, x1 = width - rm, first = (float)s->first / 20;
	x1 = x1 < x0 + 18 ? x0 + 18 : x1;   /* (never so narrow that nothing goes in it) */
	if (*label) {
		const Look *l = &d->look[p->nrun ? p->run[0].look : p->look];
		snprintf(head.label, sizeof head.label, "%s", label);
		Look plain = *l;
		plain.flags &= (uint16_t)~(L_UNDER | L_STRIKE | L_SUP | L_SUB);
		head.label_w = look_width(&plain, label, (int)strlen(label));
		head.label_x = rtl ? x1 - first - head.label_w : x0 + first;
		float past = first + head.label_w + 3;   /* (the text: at the paragraph's edge, or after a label that's longer than its room) */
		first = past > 0 ? past : 0;
	}
	int a = 0, line1 = 1;
	do {
		float l0 = rtl ? x0 : x0 + (line1 ? first : 0), l1 = rtl ? x1 - (line1 ? first : 0) : x1, x = 0;
		int i = a, brk = -1, forced = 0;
		if (f.on) {   /* (a part of a row, between what's in the way) */
			if (in == nfree)
				nfree = row_at(&f, x0, x1, free_, &skip, &turn), in = 0;
			const Gap *g = &free_[rtl ? nfree - 1 - in : in];
			l0 = g->a > l0 ? g->a : l0, l1 = g->z < l1 ? g->z : l1;
			l1 = l1 < l0 + 6 ? l0 + 6 : l1;
		}
		for (; i < natom; i++) {
			Bit *q = &atom[i];
			if (q->kind == P_TAB && q->brk == 2) {
				i++, forced = 1;
				break;
			}
			float w = q->w;
			if (q->kind == P_TAB) {
				for (int k = 0; k < s->ntab; k++)   /* (a stop of its own past the edge: the line goes as far) */
					if ((float)s->tab[k].at / 20 > x + l0 + 0.5f) {
						if ((float)s->tab[k].at / 20 > l1)
							l1 = (float)s->tab[k].at / 20;
						break;
					}
				int kind, dots;
				float at = stop_of(s, x + l0, &kind, &dots);
				w = kind == TAB_LEFT ? at - l0 - x : 0;
				if (kind != TAB_LEFT) {   /* (what's after it goes up to it: as if it took no room, till it does) */
					float rest = 0;
					for (int k = i + 1; k < natom && atom[k].kind != P_TAB; k++)
						rest += atom[k].w;
					w = at - l0 - x - (kind == TAB_CENTER ? rest / 2 : rest);
					w = w < 0 ? 0 : w;
				}
			}
			if (q->kind != P_SPACE && x + w > l1 - l0 + 0.05f && (i > a || w > l1 - l0)) {
				if (brk > a) {
					i = brk;
					break;
				}
				if (q->kind == P_TEXT) {   /* (one word that's too long: as many letters as go) */
					int k = q->from, n = k;
					while (n < q->to && x + look_width(&d->look[q->look], p->t + q->from, (n = on_char(p->t, q->to, k, 0)) - q->from) <= l1 - l0)
						k = n;
					if (k == q->from && i == a)
						k = on_char(p->t, q->to, k, 0);
					if (k > q->from && k < q->to) {
						Bit rest = *q;
						q->to = k, q->w = look_width(&d->look[q->look], p->t + q->from, k - q->from), q->brk = 1;
						rest.from = k, rest.w = look_width(&d->look[rest.look], p->t + k, rest.to - k);
						(void)atom_push();
						memmove(&atom[i + 2], &atom[i + 1], (size_t)(natom - i - 2) * sizeof *atom);
						atom[i + 1] = rest;
						i++;
					} else if (i == a)
						i++;
				} else if (i == a)
					i++;
				break;
			}
			x += w;
			if (q->brk)
				brk = i + 1;
		}
		line_make(d, p, s, rtl, a, i, l0, l1, i >= natom || forced);
		int more = forced && i >= natom;
		a = i, line1 = 0;
		if (f.on) {
			Line *q = &lines[nlines - 1];
			if (!in && q->h > f.h + 0.1f && f.y + q->h > foot_of(f.page) + 0.05f && f.y > top_of(f.page) + 0.5f)   /* (taller than it looked) */
				turn = 1, f.page++, f.y = top_of(f.page), skip = 0;
			q->skip = in ? 0 : skip, q->turn = (uint8_t)(!in && turn), q->beside = a < natom && !forced && in + 1 < nfree;
			tall = !in || q->h > tall ? q->h : tall, height += q->skip;
			if (q->beside)
				in++;
			else
				in = nfree, f.y += tall, height += tall;
		}
		if (more) {   /* (a line begun, with nothing on it yet) */
			line_make(d, p, s, rtl, a, a, x0, x1, 1);
			break;
		}
	} while (a < natom);
	Laid *l = grown(NULL, sizeof *l + (size_t)nlines * sizeof *lines + (size_t)npiece * sizeof *piece + 16);
	*l = head;
	l->nline = nlines, l->npiece = npiece, l->fields = fields;
	l->line = (Line *)(l + 1), l->piece = (Piece *)(l->line + nlines);
	memcpy(l->line, lines, (size_t)nlines * sizeof *lines);
	if (npiece)
		memcpy(l->piece, piece, (size_t)npiece * sizeof *piece);
	for (int i = 0; i < nlines && !f.on; i++)
		l->height += lines[i].h;
	l->height += height, l->round = f.on;
	return l;
}

/* ---------- into pages ---------- */

static struct { int list, n[9]; } counted[64];   /* (how far each list has got) */
static int ncounted;

void label_next(const Doc *d, const Set *s, char *out, size_t n)
{
	*out = 0;
	if (!s->list || s->list > d->nlist)
		return;
	int i = 0;
	while (i < ncounted && counted[i].list != s->list)
		i++;
	if (i == ncounted) {
		if (ncounted == 64)
			i = 0;
		else
			ncounted++;
		counted[i].list = s->list;
		for (int k = 0; k < 9; k++)
			counted[i].n[k] = d->list[s->list - 1].lv[k].from - 1;
	}
	int lv = s->level > 8 ? 8 : s->level;
	for (int k = 0; k < lv; k++)   /* (one that starts deeper: as if those above it had begun) */
		if (counted[i].n[k] < d->list[s->list - 1].lv[k].from)
			counted[i].n[k] = d->list[s->list - 1].lv[k].from;
	counted[i].n[lv]++;
	for (int k = lv + 1; k < 9; k++)
		counted[i].n[k] = d->list[s->list - 1].lv[k].from - 1;
	list_label(d, s, counted[i].n, out, n);
}

/* ---------- shapes, and what's written in them ---------- */

static Laid *laid(Doc *d, Para *p, float width, int page, const char *label);

static int floats(const Para *p, const Drawn *w)   /* (it has a place of its own, out of the line) */
{
	return w->go != IN_LINE && !writing && !(p->table && (w->go == AROUND || w->go == ABOVE_BELOW));   /* (in a cell, what it'd go round is in its line: nothing's under it) */
}

static float cell_width(const Table *t, const Para *p)   /* (within its lines) */
{
	int32_t sum = 0;
	if (p->row < t->rows)
		for (int c = p->col; c < t->cols && c < p->col + cell_of(t, p->row, p->col)->across; c++)
			sum += t->width[c];
	float w = (float)(sum - 2 * t->pad) / 20;
	return w < 12 ? 12 : w;
}

static float table_wide(const Table *t)
{
	int32_t w = 0;
	for (int c = 0; c < t->cols; c++)
		w += t->width[c];
	return (float)w / 20;
}
static float table_x(const Table *t, float room) { return t->align == A_CENTER ? (room - table_wide(t)) / 2 : t->align == A_END ? room - table_wide(t) : -(float)t->pad / 20; }

/* a table's paragraphs (from, to end) laid out, each as wide as its cell: where each row's begin, and how tall each has to be */
static void table_rows(Doc *d, Text *b, const Table *t, int from, int end, int page, int *at, float *need)
{
	int k = from;
	char label[sizeof ((Laid *)0)->label];
	for (int r = 0; r < t->rows; r++) {
		float h = (float)t->height[r] / 20;
		at[r] = k;
		for (int c = -1; k < end && b->p[k].row == r;) {
			float ch = 0;
			c = b->p[k].col;
			for (int f = k; k < end && b->p[k].row == r && b->p[k].col == c; k++) {
				const Set *s = &d->set[b->p[k].set];
				label_next(d, s, label, sizeof label);
				ch += laid(d, &b->p[k], cell_width(t, &b->p[k]), page, label)->height + (k > f ? lay_gap(d, &b->p[k - 1], &b->p[k]) : (float)s->before / 20);
				if (!(k + 1 < end && b->p[k + 1].row == r && b->p[k + 1].col == c))
					ch += (float)s->after / 20;
			}
			if (c < t->cols && cell_of(t, r, c)->down == 1 && ch > h)
				h = ch;
		}
		need[r] = h < 6 ? 6 : h;
	}
	at[t->rows] = end;
	for (int r = 0; r < t->rows; r++)   /* (those over several rows: the last makes the room they lack) */
		for (int q = at[r]; q < at[r + 1]; q++) {
			int c = b->p[q].col, down = c < t->cols ? cell_of(t, r, c)->down : 1;
			if (down < 2 || (q > at[r] && b->p[q - 1].col == c))
				continue;
			float ch = 0, have = 0;
			for (int w = q; w < at[r + 1] && b->p[w].col == c; w++)
				ch += ((Laid *)b->p[w].laid)->height + (w > q ? lay_gap(d, &b->p[w - 1], &b->p[w]) : (float)d->set[b->p[w].set].before / 20) + (w + 1 < at[r + 1] && b->p[w + 1].col == c ? 0 : (float)d->set[b->p[w].set].after / 20);
			for (int w = r; w < r + down && w < t->rows; w++)
				have += need[w];
			if (ch > have)
				need[r + down - 1 < t->rows ? r + down - 1 : t->rows - 1] += ch - have;
		}
}

/* how far down a cell's paragraphs (from a to z) begin, for where it has them: h, how tall it is */
static float cell_down(const Doc *d, const Text *b, int a, int z, int valign, float h)
{
	float in = (float)(d->set[b->p[a].set].before + d->set[b->p[z - 1].set].after) / 20;
	for (int q = a; valign && q < z; q++)
		in += ((Laid *)b->p[q].laid)->height + (q > a ? lay_gap(d, &b->p[q - 1], &b->p[q]) : 0);
	return !valign || in > h ? 0 : valign == 1 ? (h - in) / 2 : h - in;
}

static void spot_add(Places *o, Spot s)
{
	if (o->nspot == o->cspot)
		o->spot = grown(o->spot, (size_t)(o->cspot = o->cspot ? o->cspot * 2 : 64) * sizeof *o->spot);
	o->spot[o->nspot++] = s;
}
static void box_add(Places *o, Box b)
{
	if (o->nbox == o->cbox)
		o->box = grown(o->box, (size_t)(o->cbox = o->cbox ? o->cbox * 2 : 16) * sizeof *o->box);
	o->box[o->nbox++] = b;
}
static void places_free(Places *o) { free(o->spot), free(o->box), free(o->first), *o = (Places){0}; }

static void lines_at(Places *o, int i, const Laid *l, float x, float y)   /* (a paragraph's, one under the other) */
{
	o->first[i] = o->nspot;
	for (int k = 0; k < l->nline; y += l->line[k++].h)
		spot_add(o, (Spot){i, k, 0, 0, x, y});
}

/* a table in one of those texts, all in one piece: the paragraph after it */
static int block_table(Doc *d, Text *b, int i, float w, int page, Places *o, float *y)
{
	int id = b->p[i].table, end = i;
	const Table *t = d->table[id - 1];
	while (end < b->n && b->p[end].table == id)
		end++;
	int *at = grown(NULL, (size_t)(t->rows + 1) * sizeof *at);
	float *need = grown(NULL, (size_t)(t->rows + 1) * sizeof *need), x0 = table_x(t, w), pad = (float)t->pad / 20;
	table_rows(d, b, t, i, end, page, at, need);
	for (int r = 0; r < t->rows; *y += need[r++]) {
		for (int a = at[r], z; o && a < at[r + 1]; a = z) {
			int c = b->p[a].col;
			const CellLook *k = c < t->cols ? cell_of(t, r, c) : NULL;
			float x = x0 + pad, h = 0;
			for (z = a; z < at[r + 1] && b->p[z].col == c; z++)
				;
			for (int q = 0; q < c && q < t->cols; q++)
				x += (float)t->width[q] / 20;
			for (int q = r; q < t->rows && q < r + (k ? k->down : 1); q++)
				h += need[q];
			float cy = *y + cell_down(d, b, a, z, k ? k->valign : 0, h) + (float)d->set[b->p[a].set].before / 20;
			for (int q = a; q < z; q++) {
				const Laid *l = b->p[q].laid;
				cy += q > a ? lay_gap(d, &b->p[q - 1], &b->p[q]) : 0;
				lines_at(o, q, l, x, cy), cy += l->height;
			}
		}
		float x = x0;
		for (int c = 0; o && c < t->cols; x += (float)t->width[c++] / 20) {
			float cw = 0;
			if (cell_of(t, r, c)->gone == 1)
				continue;
			for (int q = c; q < t->cols && q < c + cell_of(t, r, c)->across; q++)
				cw += (float)t->width[q] / 20;
			box_add(o, (Box){id, r, c, 0, 1, 1, x, *y, cw, need[r]});
		}
	}
	free(at), free(need);
	return end;
}

/* a text that isn't the page's own (a shape's, a header's), laid out by itself, so wide: how tall it is; and, in o, where everything is
   from its corner. (writing: what's drawn in a shape's text is in its lines) */
static float block(Doc *d, int text, float w, int page, Places *o)
{
	Text *t = &d->text[text];
	char label[sizeof ((Laid *)0)->label];
	float y = 0;
	int own = 0;
	struct { int list, n[9]; } was[64];   /* (each block's own: one may be in another) */
	int nwas = ncounted;
	for (int i = 0; i < t->n; i++)
		own |= d->set[t->p[i].set].list;
	if (own)   /* (its lists are counted by themselves) */
		memcpy(was, counted, sizeof was), ncounted = 0;
	if (o) {
		o->nspot = o->nbox = 0;
		if (t->n + 1 > o->cfirst)
			o->first = grown(o->first, (size_t)(o->cfirst = t->n + 1) * sizeof *o->first);
	}
	writing += text >= TEXTS;
	for (int i = 0; i < t->n;) {
		Para *p = &t->p[i];
		if (p->table && p->table <= d->ntable) {
			y += i && !t->p[i - 1].table ? (float)d->set[t->p[i - 1].set].after / 20 : 0;
			i = block_table(d, t, i, w, page, o, &y);
			continue;
		}
		label_next(d, &d->set[p->set], label, sizeof label);
		const Laid *l = laid(d, p, w, page, label);
		y += !i ? 0 : t->p[i - 1].table ? (float)d->set[p->set].before / 20 : lay_gap(d, &t->p[i - 1], p);
		if (o)
			lines_at(o, i, l, 0, y);
		y += l->height, i++;
	}
	writing -= text >= TEXTS;
	if (own)
		memcpy(counted, was, sizeof was), ncounted = nwas;
	return y;
}

/* where what's written in it goes: from its corner; tall: how tall it is */
typedef struct { float x, y, w, tall, h; } Within;   /* (h: the shape's, that may be as tall as what's in it) */
static Within within(Doc *d, int drawn, int page)
{
	const Drawn *w = d->drawn[drawn - 1];
	const Shape *s = w->s;
	const Table *t = cells_of(d, drawn);
	Within o = {.h = (float)s->h};
	double q[4];
	if (t) {   /* (as big as it is, its edge where the cell's text begins) */
		o.w = table_wide(t), o.x = -table_x(t, o.w), o.h = o.tall = block(d, w->text, o.w, page, NULL);
		return o;
	}
	if (!w->text)
		return o;
	geom_text(s, q);
	float room = (float)(q[2]) - s->in[0] - s->in[2];
	o.x = (float)q[0] + s->in[0], o.w = room < 12 ? 12 : room;
	if (!s->wrap) {   /* (as wide as its longest line) */
		const Text *t = &d->text[w->text];
		float most = 12;
		(void)block(d, w->text, 20000, page, NULL);
		for (int i = 0; i < t->n; i++) {
			const Laid *l = t->p[i].laid;
			const Set *k = &d->set[t->p[i].set];
			for (int n = 0; n < l->nline; n++)
				most = l->line[n].w + (float)(k->left + (k->first > 0 ? k->first : 0)) / 20 > most ? l->line[n].w + (float)(k->left + (k->first > 0 ? k->first : 0)) / 20 : most;
		}
		int side = t->n ? d->set[t->p[0].set].align : A_START;
		most += 1, o.x += side == A_CENTER ? (o.w - most) / 2 : side == A_END ? o.w - most : 0, o.w = most;
	}
	o.tall = block(d, w->text, o.w, page, NULL);
	float edges = s->in[1] + s->in[3], in = (float)q[3];
	if (s->fit == FIT_GROW)
		o.h = o.tall + edges + (float)s->h - in, o.h = o.h < 8 ? 8 : o.h, in = o.tall + edges;
	o.y = (float)q[1] + s->in[1] + (s->valign ? (in - edges - o.tall) / (s->valign == 1 ? 2 : 1) : 0);
	return o;
}

float drawn_tall(Doc *d, int drawn) { return within(d, drawn, 0).h; }

static float drawn_wide(const Doc *d, int drawn)
{
	const Table *t = cells_of(d, drawn);
	return t ? table_wide(t) : (float)d->drawn[drawn - 1]->s->w;
}

/* ---------- a table in a cell, from page to page ---------- */

typedef struct { float a, z; } Reach;
static int higher(const void *a, const void *b) { float x = ((const Reach *)a)->a, y = ((const Reach *)b)->a; return x < y ? -1 : x > y; }

/* how far down a text can be cut with no line of it in two: where its rows end, or between two lines. at: malloc'd, from 0 to all of it; how many parts */
static int parts(const Doc *d, int text, const Places *o, float tall, float **at)
{
	Reach *r = grown(NULL, (size_t)(o->nspot + o->nbox + 1) * sizeof *r);
	float low = 0, *p = grown(NULL, (size_t)(o->nspot + 2) * sizeof *p);
	int n = 0;
	for (int i = 0; i < o->nspot; i++) {
		const Spot *s = &o->spot[i];
		r[i] = (Reach){s->y, s->y + ((const Laid *)d->text[text].p[s->p].laid)->line[s->line].h};
	}
	for (int i = 0; i < o->nbox; i++)
		r[o->nspot + i] = (Reach){o->box[i].y, 0};
	qsort(r, (size_t)o->nspot, sizeof *r, higher), qsort(r + o->nspot, (size_t)o->nbox, sizeof *r, higher);
	p[0] = 0;
	for (int i = 0, k = 0; i < o->nspot; i++) {
		if (i && r[i].a > low - 0.05f && r[i].a > p[n] + 0.05f && low > p[n] + 0.05f) {
			float cut = r[i].a;
			while (k < o->nbox && r[o->nspot + k].a < low - 0.05f)
				k++;
			if (k < o->nbox && r[o->nspot + k].a < cut)   /* (a row begins between them) */
				cut = r[o->nspot + k].a;
			p[++n] = cut;
		}
		low = r[i].z > low ? r[i].z : low;
	}
	p[++n] = tall;
	free(r), *at = p;
	return n;
}

/* a paragraph that's a table in a cell: a line for each part of it */
static Laid *laid_cut(const Doc *d, const Para *p, Laid *l, float width, int n, const float *at)
{
	int k = para_cells(d, p);
	const Table *t = cells_of(d, k);
	float w = table_wide(t);
	Laid *o = grown(NULL, sizeof *o + (size_t)n * (sizeof(Line) + sizeof(Piece)) + 16);
	*o = *l, o->cut = 1, o->nline = o->npiece = n, o->height = at[n], *o->label = 0;
	o->line = (Line *)(o + 1), o->piece = (Piece *)(o->line + n);
	for (int i = 0; i < n; i++) {
		o->line[i] = (Line){.from = 0, .to = 3, .piece = i, .npiece = 1, .asc = at[i + 1] - at[i], .h = at[i + 1] - at[i], .w = w, .skip = at[i]};
		o->piece[i] = (Piece){.from = 0, .to = 3, .x = t->align == A_CENTER ? (width - w) / 2 : t->align == A_END ? width - w : 0, .w = w, .look = p->run[0].look, .kind = P_OBJECT};
	}
	free(l);
	return o;
}

/* how big the shapes in a paragraph's lines are; sum: something that changes when they do */
static Sized *sizes(Doc *d, const Para *p, int page, int *n, float *sum)
{
	Sized *o = NULL;
	*n = 0, *sum = 0;
	for (int r = 0, a = 0; r < p->nrun; a = p->run[r++].end) {
		int k = d->look[p->run[r].look].drawn;
		if (!k || k > d->ndrawn || strncmp(p->t + a, OBJECT, 3) || floats(p, d->drawn[k - 1]))
			continue;
		o = grown(o, (size_t)(*n + 1) * sizeof *o);
		o[*n] = (Sized){k, drawn_wide(d, k), within(d, k, page).h};
		*sum += o[*n].w * 7 + o[(*n)].h, ++*n;
	}
	return o;
}

static Laid *laid(Doc *d, Para *p, float width, int page, const char *label)
{
	Laid *l = p->laid;
	Sized *z = NULL;
	int n = 0, cells = d->ndrawn ? para_cells(d, p) : 0, ncut = 0;
	float sum = 0, *cut = NULL;
	if (l && !l->drawn && !l->round && !flow.on && fabsf(l->width - width) < 0.01f && !strcmp(l->label, label) && (!l->fields || (l->page == page && l->pages == lay.pages && l->names == names)))
		return l;
	if (d->ndrawn) {
		Flow f = flow;
		flow.on = 0, z = sizes(d, p, page, &n, &sum);
		if (cells) {
			Places o = {0};
			int t = d->drawn[cells - 1]->text;
			ncut = parts(d, t, &o, block(d, t, drawn_wide(d, cells), page, &o), &cut);
			for (int i = 0; i < ncut; i++)   /* (where they are is what it's like too) */
				sum += cut[i] * (float)(i + 1);
			places_free(&o);
		}
		flow = f;
	}
	if (l && l->drawn && !l->round && !flow.on && fabsf(l->sizes - sum) < 0.01f && fabsf(l->width - width) < 0.01f && !strcmp(l->label, label) && (!l->fields || (l->page == page && l->pages == lay.pages && l->names == names))) {
		free(z), free(cut);
		return l;
	}
	sized = z, nsized = n;
	l = para_lay(d, p, width, page, label);   /* (the label may be the old one's) */
	if (cells && !l->round)
		l = laid_cut(d, p, l, width, ncut, cut);
	free(cut);
	l->drawn = n > 0, l->sizes = sum;
	sized = NULL, nsized = 0;
	free(z), free(p->laid);
	return p->laid = l;
}

Laid *lay_alone(Doc *d, Para *p, float width, int page, const char *label) { return laid(d, p, width, page, label); }
void label_begin(void) { ncounted = 0; }

float lay_width(const Doc *d, int text, int i)
{
	const Para *p = &d->text[text].p[i];
	float w = (float)(d->page.w - d->page.left - d->page.right);
	if (p->table && p->table <= d->ntable)
		return cell_width(d->table[p->table - 1], p);
	if (text >= TEXTS && !note_with(d, text))
		return drawn_with(d, text) ? within((Doc *)d, drawn_with(d, text), 0).w : 12;
	return w < 12 ? 12 : w;
}

/* the room between two paragraphs */
float lay_gap(const Doc *d, const Para *a, const Para *b)
{
	const Set *x = &d->set[a->set], *y = &d->set[b->set];
	return x->tight && y->tight && x->style == y->style ? 0 : (float)(d->adds ? x->after + y->before : x->after > y->before ? x->after : y->before) / 20;
}

float lay_margin(const Doc *d, int text, float *width, float *height)
{
	float h;
	if (text >= TEXTS && !note_with(d, text)) {
		const Put *q = lay_put(d, text);
		Within in = {0};
		if (drawn_with(d, text))
			in = within((Doc *)d, drawn_with(d, text), q && q->page > 0 ? q->page : 0);
		*width = in.w, *height = in.tall;
		return (q ? q->y : 0) + in.y;
	}
	*width = (float)(d->page.w - d->page.left - d->page.right);
	*height = h = block((Doc *)d, text, *width, 0, NULL);
	return text & 1 ? (float)d->page.head : (float)(d->page.h - d->page.foot) - h;
}

/* ---------- notes ---------- */

/* what's at the foot of each page: how much of it the notes take, how far down the text goes; and those that wait for the next, from
 * where. A note's text is laid out once, as if on the first page: what's asked of it while a paragraph is being laid is there already */
enum { RULE = 10, BETWEEN = 2 };         /* (the room its line takes, and that between two) */
static struct { float took, low; } *bottom;
static int nbottom, cbottom;             /* (how many pages have been begun) */
static struct { int text; float from; } *wait;
static int nwait, cwait;
static Doc *noted;                       /* (the document that's being laid out, when it has notes) */
static float held;                       /* (what the notes of a paragraph that goes round something will take, on a page) */
static int held_on;

static float text_w(const Doc *d)
{
	float w = (float)(d->page.w - d->page.left - d->page.right);
	return w < 12 ? 12 : w;
}

/* how far down a note's text goes in so much room, from there on: no line of it cut, in any cell */
static float cut(const Doc *d, int text, const Places *o, float tall, float from, float room)
{
	float at = from + room;
	if (at >= tall - 0.05f)
		return tall;
	for (int again = 1; again;) {
		again = 0;
		for (int i = 0; i < o->nspot; i++) {
			const Spot *s = &o->spot[i];
			float h = ((const Laid *)d->text[text].p[s->p].laid)->line[s->line].h;
			if (s->y < at - 0.05f && s->y + h > at + 0.05f)
				at = s->y, again = 1;
		}
	}
	return at < from ? from : at;
}

static void part_add(NotePart p)
{
	if (lay.nnote == lay.cnote)
		lay.note = grown(lay.note, (size_t)(lay.cnote = lay.cnote ? lay.cnote * 2 : 32) * sizeof *lay.note);
	lay.note[lay.nnote++] = p;
}

/* as much of a note as goes from y down to foot: where it ends then (from: nothing does). all: a line of it, however little room there is */
static float note_part(Doc *d, int text, float from, int page, int foot, int first, float y, float room, int all)
{
	static Places o;
	float tall = block(d, text, text_w(d), 0, &o), to = cut(d, text, &o, tall, from, room);
	if (to <= from + 0.05f && all) {
		float next = tall;
		for (int i = 0; i < o.nspot; i++) {
			float z = o.spot[i].y + ((const Laid *)d->text[text].p[o.spot[i].p].laid)->line[o.spot[i].line].h;
			next = z > from + 0.05f && z < next ? z : next;
		}
		to = next;
	}
	if (to > from + 0.05f || to >= tall - 0.05f)   /* (one with no height at all is there too) */
		part_add((NotePart){text, page, foot, first, from, to, y});
	return to >= tall - 0.05f ? 1e9f : to;
}

static void notes_put(Doc *d, int page)   /* (those that wait, as far as they go there) */
{
	int k = 0;
	for (; k < nwait; k++) {
		float took = bottom[page].took, edge = took > 0 ? BETWEEN : RULE, low = bottom[page].low, top = top_of(page), was = wait[k].from;
		int none = took <= 0 && low <= top;   /* (a page that's begun with them: some room's left for the text) */
		float room = foot_all(page) - took - edge - (none ? top + 40 : low), to = note_part(d, wait[k].text, was, page, 1, took <= 0, took + edge, room, none);
		if (to <= was + 0.05f)
			break;
		bottom[page].took += edge + lay.note[lay.nnote - 1].to - was;
		if (to < 1e8f) {
			wait[k].from = to;
			break;
		}
	}
	memmove(wait, wait + k, (size_t)(nwait -= k) * sizeof *wait);
}

static void pages_begin(int page)
{
	for (; nbottom <= page; nbottom++) {
		if (nbottom == cbottom)
			bottom = grown(bottom, (size_t)(cbottom = cbottom ? cbottom * 2 : 32) * sizeof *bottom);
		bottom[nbottom].took = 0, bottom[nbottom].low = top_of(nbottom);
		if (nwait)
			notes_put(noted, nbottom);
	}
}

static float foot_of(int page)
{
	if (!noted || page < 0)
		return foot_all(page);
	pages_begin(page);
	return foot_all(page) - bottom[page].took - (page == held_on ? held : 0);
}

static void low_at(int page, float y)    /* (the text goes that far down) */
{
	if (!noted || page < 0)
		return;
	pages_begin(page);
	bottom[page].low = y > bottom[page].low ? y : bottom[page].low;
}

/* the next footnote of a paragraph from a byte of it on, up to another: its text, 0 none */
static int note_next(const Doc *d, const Para *p, int *run, int from, int to)
{
	for (; *run < p->nrun; ++*run) {
		int a = *run ? p->run[*run - 1].end : 0;
		const Look *l = &d->look[p->run[*run].look];
		if (a >= to)
			break;
		if (a >= from && l->field == FIELD_NOTE && l->note && l->note <= d->nnote && !d->note[l->note - 1].end)
			return ++*run, d->note[l->note - 1].text;
	}
	return 0;
}

/* how much room its footnotes ask for: least: what they can do with, the rest of them on the next page */
static float notes_tall(Doc *d, const Para *p, int from, int to, float *least)
{
	float h = 0;
	int t, run = 0, n = 0;
	*least = 0;
	while (noted && (t = note_next(d, p, &run, from, to))) {
		h += block(d, t, text_w(d), 0, NULL) + (n++ ? BETWEEN : 0);
		if (n == 1) {
			const Laid *l = d->text[t].p[0].laid;
			*least = l->line[0].h + (l->nline > 1 ? l->line[1].h : 0);
		}
	}
	*least = *least < h ? *least : h;
	return h;
}

/* whether a line that tall, there, has to go to the next page for its footnotes' sake: a short one goes with its line, a long one begins under it */
static int notes_over(Doc *d, const Para *p, int from, int to, int page, float y, float h)
{
	float least, tall = notes_tall(d, p, from, to, &least);
	if (tall <= 0 || nwait)
		return 0;
	float room = foot_of(page) - y - h - (bottom[page].took > 0 ? BETWEEN : RULE);
	return tall > room + 0.05f && (tall < (foot_all(page) - top_of(page)) * 0.4f || least > room);
}

static void notes_take(Doc *d, const Para *p, int from, int to, int page, float low)   /* (they're to be there: or as soon as they can) */
{
	int t, run = 0, some = 0;
	low_at(page, low);
	while (noted && (t = note_next(d, p, &run, from, to))) {
		if (nwait == cwait)
			wait = grown(wait, (size_t)(cwait = cwait ? cwait * 2 : 16) * sizeof *wait);
		wait[nwait].text = t, wait[nwait++].from = 0, some = 1;
	}
	for (int k = page; some && nwait && k < nbottom; k++)
		notes_put(d, k);
}

/* after the text: what's left of the footnotes, then the endnotes, from y down on that page; the last page */
static int notes_end(Doc *d, int page, float y)
{
	int first = 1;
	while (nwait)
		pages_begin(nbottom);
	page = nbottom - 1 > page ? nbottom - 1 : page;
	for (int i = 0; i < d->text[BODY].n; i++)
		for (int r = 0; r < d->text[BODY].p[i].nrun; r++) {
			const Look *l = &d->look[d->text[BODY].p[i].run[r].look];
			if (l->field != FIELD_NOTE || !l->note || l->note > d->nnote || !d->note[l->note - 1].end)
				continue;
			for (float from = 0; from < 1e8f;) {
				float edge = first ? RULE : from > 0 ? 0 : BETWEEN, room = foot_of(page) - y - edge, to = note_part(d, d->note[l->note - 1].text, from, page, 0, first, y + edge, room, y <= top_of(page) + 0.5f);
				if (to > from + 0.05f) {
					const NotePart *q = &lay.note[lay.nnote - 1];
					y = q->y + q->to - q->from, first = 0, from = to;
				}
				if (from < 1e8f)
					page++, y = top_of(page);
			}
		}
	for (int i = 0; i < lay.nnote; i++)   /* (how much there is at a page's foot is known now) */
		if (lay.note[i].foot)
			lay.note[i].y += foot_all(lay.note[i].page) - bottom[lay.note[i].page].took;
	return page;
}

static void note_places(Doc *d, int text, Places *o)
{
	(void)block(d, text, text_w(d), 0, o);
	for (int k = 0; k < o->nspot + o->nbox; k++) {
		Spot *s = k < o->nspot ? &o->spot[k] : NULL;
		Box *b = s ? NULL : &o->box[k - o->nspot];
		float y = s ? s->y : b->y;
		int page = page_of_note(text);
		for (int i = 0; i < lay.nnote; i++) {
			const NotePart *q = &lay.note[i];
			if (q->text != text || y < q->from - 0.05f || y > q->to - 0.05f)
				continue;
			page = q->page, y += q->y - q->from;
			break;
		}
		page = page < 0 ? 0 : page;
		if (s)
			s->page = page, s->y = y, s->x += (float)d->page.left;
		else
			b->page = page, b->y = y, b->x += (float)d->page.left;
	}
}

int page_of_note(int text)
{
	for (int i = 0; i < lay.nnote; i++)
		if (lay.note[i].text == text)
			return lay.note[i].page;
	return -1;
}

int note_under(const Doc *d, int page, float y)
{
	(void)d;
	for (int i = 0; i < lay.nnote; i++) {
		const NotePart *q = &lay.note[i];
		if (q->page == page && y >= q->y - (q->first ? RULE / 2.0f : BETWEEN / 2.0f) && y < q->y + q->to - q->from + BETWEEN / 2.0f)
			return q->text;
	}
	return 0;
}

/* a cell's paragraphs, a to z, down from y on a page: from page to page when they may; the page they end on */
static int cell_flow(Doc *d, int a, int z, float x, float *y, int page, int flow, float under, int copy)   /* (under: a first row that's on every page takes so much) */
{
	float at = *y;
	for (int i = a; i < z; i++) {
		Para *p = &d->text[BODY].p[i];
		const Laid *l = p->laid;
		if (!copy)
			lay.body.first[i] = lay.body.nspot;
		at += i > a ? lay_gap(d, &d->text[BODY].p[i - 1], p) : (float)d->set[p->set].before / 20;
		for (int k = 0; k < l->nline; k++) {
			const Line *q = &l->line[k];
			if (flow && at > top_of(page) + 1 && (at + q->h > foot_of(page) || (!copy && notes_over(d, p, q->from, q->to, page, at, q->h))))
				page++, at = top_of(page) + under;
			spot_add(&lay.body, (Spot){i, k, page, copy, x, at});
			at += q->h;
			if (!copy)
				notes_take(d, p, q->from, q->to, page, at);
		}
	}
	*y = at + (z > a ? (float)d->set[d->text[BODY].p[z - 1].set].after / 20 : 0);
	return page;
}

/* where a joined cell's text ends: its last row goes down to there at least */
typedef struct { int page; float y; } Till;
static void till_at(Till *t, int page, float y)
{
	if (page > t->page || (page == t->page && y > t->y))
		*t = (Till){page, y};
}

/* a row, its cells' paragraphs from a (they're laid already): where it ends. till: each row's; cut: it can go on from this page to the next; under: what the first row takes, when it's on every page */
static void row_place(Doc *d, const Table *t, int table, int r, int a, int z, float need, float *y, int *page, Till *till, float under, int copy, int cut)
{
	float x0 = (float)d->page.left + table_x(t, (float)(d->page.w - d->page.left - d->page.right)), from = *y, pad = (float)t->pad / 20;
	int first = *page, flow = need > (cut ? foot_of(*page) - *y : foot_of(*page) - top_of(*page));
	Till low = {first, from + (flow ? 0 : need)};
	if (!flow)
		low_at(first, from + need);
	for (int i = a; i < z;) {
		int c = d->text[BODY].p[i].col, k = i;
		while (k < z && d->text[BODY].p[k].col == c)
			k++;
		float x = x0 + pad, cy = from;
		for (int q = 0; q < c && q < t->cols; q++)
			x += (float)t->width[q] / 20;
		const CellLook *cl = c < t->cols ? cell_of(t, r, c) : NULL;
		if (cl && cl->valign && !flow && cl->down == 1)
			cy += cell_down(d, &d->text[BODY], i, k, cl->valign, need);
		int over = !copy && cl && cl->down > 1, pg = cell_flow(d, i, k, x, &cy, first, flow || over, over ? under : 0, copy);
		if (over)
			till_at(&till[r + cl->down - 1 < t->rows ? r + cl->down - 1 : t->rows - 1], pg, cy);
		else if (flow)
			till_at(&low, pg, cy);
		i = k;
	}
	if (!copy)
		till_at(&low, till[r].page, till[r].y);
	for (int c = 0; c < t->cols; c++) {
		const CellLook *cl = cell_of(t, r, c);
		float x = x0, w = 0;
		if (cl->gone == 1)   /* (beside another, over it) */
			continue;
		for (int q = 0; q < c; q++)
			x += (float)t->width[q] / 20;
		for (int q = c; q < t->cols && q < c + cl->across; q++)
			w += (float)t->width[q] / 20;
		for (int pg = first; pg <= low.page; pg++) {
			float a0 = pg == first ? from : top_of(pg), z0 = pg == low.page ? low.y : foot_of(pg);
			box_add(&lay.body, (Box){table, r, c, pg, pg == first, pg == low.page, x, a0, w, z0 - a0});
		}
	}
	*y = low.y, *page = low.page;
}

/* a table's row, down past what's in its way (beside it there's no room, for a table) */
static float past(int page, float y, float h, float x, const Table *t)
{
	float w = 0, was = y;
	for (int c = 0; c < t->cols; c++)
		w += (float)t->width[c] / 20;
	for (int i = 0, k = 0; i < nzone && k < 1000; i++)
		if (in_way(&zone[i], page, y, h) && zone[i].x0 < x + w && zone[i].x1 > x)
			y = zone[i].y1, i = -1, k++;
	return y < foot_of(page) ? y : was;
}

static int table_place(Doc *d, int i, float *y, int *page)   /* (the paragraph after it) */
{
	Text *b = &d->text[BODY];
	int id = b->p[i].table, end = i;
	const Table *t = d->table[id - 1];
	while (end < b->n && b->p[end].table == id)
		end++;
	static int *at;
	static float *need;
	static Till *till;
	static int cat;
	if (t->rows + 1 > cat)
		at = grown(at, (size_t)(cat = t->rows * 2 + 8) * sizeof *at), need = grown(need, (size_t)cat * sizeof *need), till = grown(till, (size_t)cat * sizeof *till);
	table_rows(d, b, t, i, end, *page, at, need);
	int heads = t->head && need[0] < (foot_of(*page) - top_of(*page)) / 3;
	for (int r = 0; r < t->rows; r++)
		till[r] = (Till){-1, 0};
	for (int r = 0; r < t->rows; r++) {
		if (nzone)
			*y = past(*page, *y, need[r], (float)d->page.left + table_x(t, (float)(d->page.w - d->page.left - d->page.right)), t);
		float notes = 0, least = 0;
		int cut = 0;
		for (int k = at[r]; k < at[r + 1]; k++) {
			float some;
			cut |= ((const Laid *)b->p[k].laid)->cut;
			if (!noted)
				continue;
			notes += notes_tall(d, &b->p[k], 0, b->p[k].n, &some);
			least = some > least ? some : least;
		}
		if (notes > 0)
			notes = (notes > (foot_all(*page) - top_of(*page)) * 0.4f ? least : notes) + RULE;
		if (*y + need[r] + notes > foot_of(*page) && *y > top_of(*page) + 1 && ((need[r] <= foot_of(*page) - top_of(*page) && !cut) || *y > foot_of(*page) - 40)) {
			++*page, *y = top_of(*page);
			if (heads && r > 0)
				row_place(d, t, id, 0, at[0], at[1], need[0], y, page, till, 0, 1, 0);
		}
		row_place(d, t, id, r, at[r], at[r + 1], need[r], y, page, till, heads && r > 0 ? need[0] : 0, 0, cut);
	}
	return end;
}

static int same_kind(const Doc *d, const Para *a, const Para *b)   /* (no room between them) */
{
	const Set *x = &d->set[a->set], *y = &d->set[b->set];
	return x->tight && y->tight && x->style == y->style && !a->table && !b->table;
}

/* ---------- shapes on their pages ---------- */

static void put_push(Put p)
{
	if (lay.nput == lay.cput)
		lay.put = grown(lay.put, (size_t)(lay.cput = lay.cput ? lay.cput * 2 : 16) * sizeof *lay.put);
	lay.put[lay.nput++] = p;
}

static float across(float a, float z, float w, int at, float by)   /* (one from a to z, or from a on) */
{
	return at == AT_START ? a : at == AT_MIDDLE ? (a + z - w) / 2 : at == AT_END ? z - w : a + by;
}

/* a paragraph's shapes that have a place of their own: where they are, and what text goes round. x, w: its column; y: its top. 1: one
   that text goes round has no room left on the page, beside or under it */
static int put_floats(Doc *d, int text, int i, int page, float x, float w, float y)
{
	const Para *p = &d->text[text].p[i];
	const Sheet *g = &d->page;
	int over = 0;
	for (int r = 0, a = 0; r < p->nrun; a = p->run[r++].end) {
		int k = d->look[p->run[r].look].drawn;
		if (!k || k > d->ndrawn || strncmp(p->t + a, OBJECT, 3) || !floats(p, d->drawn[k - 1]))
			continue;
		const Drawn *o = d->drawn[k - 1];
		const Laid *l = p->laid;
		int n = l ? line_of(l, a, 0) : 0;
		float sw = (float)o->s->w, sh = within(d, k, page < 0 ? 0 : page).h, ly = y, lx = x + (l && (o->hof == OF_LINE) ? line_x(d, p, l, n, a) : 0), pw = (float)g->w, ph = (float)g->h;
		for (int q = 0; l && q < n && !l->round; q++)
			ly += l->line[q].h;
		const float h0[] = {0, (float)g->left, x, lx, 0, pw - (float)g->right}, h1[] = {pw, pw - (float)g->right, x + w, lx, (float)g->left, pw};
		const float v0[] = {0, (float)g->top, y, ly, 0, ph - (float)g->bottom}, v1[] = {ph, ph - (float)g->bottom, y + sh, ly + sh, (float)g->top, ph};
		float px = across(h0[o->hof], h1[o->hof], sw, o->hat, (float)o->s->x), py = across(v0[o->vof], v1[o->vof], sh, o->vat, (float)o->s->y);
		if ((o->vof == OF_TEXT || o->vof == OF_LINE) && py + sh > ph)   /* (it stays on its page) */
			py = ph - sh < 0 ? 0 : ph - sh;
		put_push((Put){k, text, i, a, page, 1, o->go == BEHIND ? 0 : 2, lay.nput, o->z, px, py, sw, sh, 0, sh});
		if (o->go != AROUND && o->go != ABOVE_BELOW)
			continue;
		over |= py < y && (o->vof == OF_TEXT || o->vof == OF_LINE) && o->s->y >= 0;
		if (nzone == czone)
			zone = grown(zone, (size_t)(czone = czone ? czone * 2 : 16) * sizeof *zone);
		double t = o->s->turn * M_PI / 180, bw = (fabs(sw * cos(t)) + fabs(sh * sin(t)) - sw) / 2, bh = (fabs(sw * sin(t)) + fabs(sh * cos(t)) - sh) / 2;   /* (a turned one: the box about it) */
		zone[nzone++] = (Zone){page < 0 ? -1 : i, page, px - o->room[0] - (float)bw, py - o->room[1] - (float)bh, px + sw + o->room[2] + (float)bw, py + sh + o->room[3] + (float)bh, o->side, o->go == ABOVE_BELOW, (uint8_t)(page < 0 ? (text - HEADER) / 2 : 0), (o->vof == OF_TEXT || o->vof == OF_LINE) && py > y - 0.5f};
	}
	return over;
}

/* where on its pages a place in a table in a cell is, y down it: in one of its parts (lay.put, from a to z) */
static const Put *part_at(int a, int z, float y)
{
	for (int i = a; i < z; i++)
		if (y < lay.put[i].to - 0.05f || i == z - 1)
			return &lay.put[i];
	return NULL;
}

/* a text laid out by itself, that's all in one place or in those parts: where its lines and cells are on its pages */
static void parts_places(Doc *d, int text, int a, int z, int page, Places *o)
{
	const Within in = within(d, drawn_with(d, text), page < 0 ? 0 : page);
	(void)block(d, text, in.w, page < 0 ? 0 : page, o);
	for (int i = 0; i < o->nspot; i++) {
		const Put *q = part_at(a, z, o->spot[i].y);
		o->spot[i].page = q->page < 0 ? page : q->page, o->spot[i].x += q->x + in.x, o->spot[i].y += q->y + in.y - q->from;
	}
	for (int i = 0; i < o->nbox; i++) {
		const Put *q = part_at(a, z, o->box[i].y + 0.1f);
		o->box[i].page = q->page < 0 ? page : q->page, o->box[i].x += q->x + in.x, o->box[i].y += q->y + in.y - q->from;
	}
}

static void put_within(Doc *d, int text, int a, int z, int only);

/* those that are in a paragraph's lines, by where the text's lines are (all of them, in a table: its paragraphs' places are known once
   it's all there); and what's in the tables among them. only: nothing but those */
static void put_inline(Doc *d, int text, int i, const Places *o, int only)
{
	const Para *p = &d->text[text].p[i];
	const Laid *l = p->laid;
	for (int r = 0, a = 0; r < p->nrun; a = p->run[r++].end) {
		int k = d->look[p->run[r].look].drawn, cells = k && k <= d->ndrawn && cells_of(d, k);
		if (!k || k > d->ndrawn || strncmp(p->t + a, OBJECT, 3) || (only && !cells) || floats(p, d->drawn[k - 1]))
			continue;
		int from = lay.nput;
		for (int n = l->cut ? 0 : line_of(l, a, 0); n < l->nline; n++) {
			const Spot *q = &o->spot[o->first[i] + n];
			int page = q->page;
			float sw = drawn_wide(d, k), sh = l->cut ? l->line[n].h : within(d, k, page < 0 ? 0 : page).h, a0 = line_x(d, p, l, n, a), a1 = line_x(d, p, l, n, a + 3), top = l->cut ? l->line[n].skip : 0;
			put_push((Put){k, text, i, a, page, 0, 1, lay.nput, 0, q->x + (a0 < a1 ? a0 : a1), q->y + l->line[n].asc - sh, sw, sh, top, top + sh});
			if (!l->cut)
				break;
		}
		if (cells)
			put_within(d, d->drawn[k - 1]->text, from, lay.nput, 0);
	}
}

/* what's in a text that has a place of its own on the pages: a table in a cell in those parts, a shape's, a note's (a -1) */
static void put_within(Doc *d, int text, int a, int z, int only)
{
	int some = 0;
	for (int i = 0; i < d->text[text].n; i++)
		for (int r = 0; r < d->text[text].p[i].nrun; r++)
			some |= d->look[d->text[text].p[i].run[r].look].drawn;
	if (!some)
		return;
	Places o = {0};
	if (a < 0)
		note_places(d, text, &o);
	else
		parts_places(d, text, a, z, lay.put[a].page, &o);
	writing++;
	for (int i = 0; i < d->text[text].n; i++)
		put_inline(d, text, i, &o, only);
	writing--;
	places_free(&o);
}

static void zones_drop(int p)   /* (a paragraph's; those there from the last time are where it was then) */
{
	int k = 0;
	for (int i = 0; i < nzone; i++)
		if (zone[i].p != p)
			zone[k++] = zone[i];
	nzone = k;
}

/* a paragraph of the body, with its shapes, among those that are there: its lines, round what's in the way */
static Laid *put_para(Doc *d, int i, float w, int *page, float *y, const char *label, Laid *l)
{
	Para *p = &d->text[BODY].p[i];
	for (int again = 0; again < 2; again++) {
		int had = lay.nput, round = 0;
		float h = l->line[0].h;
		zones_drop(i);
		if (l->round)   /* (as it is with nothing in its way, to begin with) */
			free(p->laid), p->laid = NULL, l = laid(d, p, w, *page, label), h = l->line[0].h;
		if (put_floats(d, BODY, i, *page, (float)d->page.left, w, *y) && !again && *y > top_of(*page) + 0.5f) {   /* (and the paragraph goes with it) */
			lay.nput = had, ++*page, *y = top_of(*page);
			continue;
		}
		for (int k = 0; k < nzone; k++)
			round |= in_way(&zone[k], *page, *y, l->height) || (*y + l->height > foot_of(*page) && (zone[k].page > *page || zone[k].page < 0));
		if (!round)
			break;
		flow = (Flow){1, *page, (float)d->page.left, *y, h};
		if (noted) {
			float least, notes = notes_tall(d, p, 0, p->n, &least), most = (foot_of(*page) - top_of(*page)) * 0.4f;
			held = notes > most ? least : notes, held += notes > 0 ? RULE : 0, held_on = *page;
		}
		l = laid(d, p, w, *page, label);
		held = 0;
		if (!l->line[0].turn || again || *y <= top_of(*page) + 0.5f)
			break;
		lay.nput = had, ++*page, *y = top_of(*page);   /* (all of it goes to the next page: and what's with it) */
	}
	return l;
}

static void put_margins(Doc *d)   /* (the header's and the footer's) */
{
	zones_drop(-1);
	for (int t = HEADER; t < TEXTS; t++) {
		if (!margin_there(d, t))
			continue;
		float w, h, y = lay_margin(d, t, &w, &h);
		Places o = {0};
		(void)block(d, t, w, 0, &o);
		for (int i = 0; i < o.nspot; i++)
			o.spot[i].page = -1, o.spot[i].x += (float)d->page.left, o.spot[i].y += y;
		for (int i = 0; i < d->text[t].n; i++) {
			const Spot *q = &o.spot[o.first[i]];
			put_floats(d, t, i, -1, q->x, ((Laid *)d->text[t].p[i].laid)->width, q->y), put_inline(d, t, i, &o, 0);
		}
		places_free(&o);
	}
}

static int lower(const void *a, const void *b)
{
	const Put *x = a, *y = b;
	return x->layer != y->layer ? x->layer - y->layer : x->z != y->z ? (x->z < y->z ? -1 : 1) : x->order - y->order;
}

static void place_all(Doc *d)
{
	Text *b = &d->text[BODY];
	float w, h, y;
	int page = 0;
	first_own = d->page.other_first, even_own = d->page.other_even;
	for (int k = 0; k < 3; k++) {
		int hd = HEADER + 2 * k, ft = FOOTER + 2 * k;
		float top = (float)d->page.top, foot = (float)(d->page.h - d->page.bottom), m = lay_margin(d, hd, &w, &h);
		top = m + h + 4 > top && (d->text[hd].n > 1 || d->text[hd].p[0].n) ? m + h + 4 : top;
		m = lay_margin(d, ft, &w, &h);
		foot = m - 4 < foot && (d->text[ft].n > 1 || d->text[ft].p[0].n) ? m - 4 : foot;
		body_of[k].top = top, body_of[k].foot = foot < top + 40 ? top + 40 : foot;
	}
	lay.body.nspot = lay.body.nbox = lay.nput = lay.nnote = 0, ncounted = 0, y = top_of(0);
	nbottom = nwait = 0, noted = NULL;
	for (int i = 0; i < d->nnote; i++)
		if (d->note[i].there)
			(void)block(d, d->note[i].text, text_w(d), 0, NULL), noted = d;
	if (d->ndrawn)
		put_margins(d);
	if (b->n + 1 > lay.body.cfirst)
		lay.body.first = grown(lay.body.first, (size_t)(lay.body.cfirst = b->n * 3 / 2 + 64) * sizeof *lay.body.first);
	for (int i = 0; i < b->n;) {
		Para *p = &b->p[i];
		if (p->table && p->table <= d->ntable) {
			int from = i;
			i = table_place(d, i, &y, &page);
			for (int k = from; k < i && d->ndrawn; k++) {
				const Spot *q = &lay.body.spot[lay.body.first[k]];
				int on = q->page;
				float qx = q->x, qy = q->y;
				zones_drop(k), put_floats(d, BODY, k, on, qx, ((Laid *)b->p[k].laid)->width, qy), put_inline(d, BODY, k, &lay.body, 0);
			}
			continue;
		}
		const Set *s = &d->set[p->set];
		char label[sizeof ((Laid *)0)->label];
		label_next(d, s, label, sizeof label);
		Laid *l = laid(d, p, w, page, label);
		if (s->breaks && (i > 0) && (y > top_of(page) || lay.body.nspot))
			page++, y = top_of(page);
		float before = y > top_of(page) + 0.5f || !lay.body.nspot || s->breaks ? (float)s->before / 20 : 0;
		if (i > 0 && y > top_of(page) + 0.5f && !b->p[i - 1].table) {   /* (between two: the larger of what each asks for, as Word has it) */
			float after = (float)d->set[b->p[i - 1].set].after / 20;
			before = same_kind(d, &b->p[i - 1], p) ? 0 : d->adds ? before : before > after ? before - after : 0;
		}
		/* what must stay with it: all of it, or its first two lines; and, of one kept with the next, those of the next */
		float must = before;
		for (int k = 0; k < l->nline && (k < 2 || s->whole || l->nline == 3 || s->keep); k++)
			must += l->line[k].h;
		for (int q = i, n = 0; d->set[b->p[q].set].keep && q + 1 < b->n && n < 12; q++, n++) {
			Para *nx = &b->p[q + 1];
			const Laid *o = nx->table ? NULL : laid(d, nx, w, page, nx->laid ? ((Laid *)nx->laid)->label : "");
			must += (float)(d->set[b->p[q].set].after > d->set[nx->set].before ? d->set[b->p[q].set].after : d->set[nx->set].before) / 20 + (o ? o->line[0].h + (o->nline > 1 ? o->line[1].h : 0) : 20);
		}
		if (noted && l->nline) {   /* (and their footnotes) */
			float least, notes = notes_tall(d, p, l->line[0].from, l->line[l->nline > 1 ? 1 : 0].to, &least);
			must += notes > 0 ? (notes > (foot_all(page) - top_of(page)) * 0.4f ? least : notes) + (bottom && foot_of(page) < foot_all(page) ? BETWEEN : RULE) : 0;
		}
		if (y + must > foot_of(page) + 0.05f && y > top_of(page) + 0.5f && must < foot_of(page) - top_of(page))
			page++, y = top_of(page), before = 0;
		if (l->fields && l->page != page)
			l = laid(d, p, w, page, label);
		lay.body.first[i] = lay.body.nspot;
		y += before;
		if (d->ndrawn)
			l = put_para(d, i, w, &page, &y, label, l);
		float tall = 0;
		for (int k = 0; k < l->nline && l->round; k++) {   /* (its pages turn where they did when it was laid) */
			const Line *q = &l->line[k];
			if (q->turn)
				page++, y = top_of(page);
			y += q->skip, tall = q->h > tall ? q->h : tall;
			spot_add(&lay.body, (Spot){i, k, page, 0, (float)d->page.left, y});
			notes_take(d, p, q->from, q->to, page, y + tall);
			if (!q->beside)
				y += tall, tall = 0;
		}
		for (int k = 0; k < l->nline && !l->round; k++) {
			int next = y + l->line[k].h > foot_of(page) + 0.05f && y > top_of(page) + 0.5f;
			if (!next && k == l->nline - 2 && k > 1 && y + l->line[k].h + l->line[k + 1].h > foot_of(page) + 0.05f && y > top_of(page) + 0.5f)   /* (its last line wouldn't be left alone) */
				next = 1;
			next |= noted && y > top_of(page) + 0.5f && notes_over(d, p, l->line[k].from, l->line[k].to, page, y, l->line[k].h);
			if (next)
				page++, y = top_of(page);
			spot_add(&lay.body, (Spot){i, k, page, 0, (float)d->page.left, y});
			y += l->line[k].h;
			notes_take(d, p, l->line[k].from, l->line[k].to, page, y);
		}
		if (d->ndrawn)
			put_inline(d, BODY, i, &lay.body, 0);
		if (!(i + 1 < b->n && same_kind(d, p, &b->p[i + 1])))
			y += (float)s->after / 20;
		i++;
	}
	lay.body.first[b->n] = lay.body.nspot;
	lay.pages = (noted ? notes_end(d, page, y) : page) + 1;
	noted = NULL;
	for (int i = 0; i < d->nnote && d->ndrawn; i++)   /* (the tables in cells that are in a note, or in a shape: what's there to be typed in) */
		if (d->note[i].there)
			put_within(d, d->note[i].text, -1, 0, 1);
	for (int i = 0; i < lay.nput; i++)
		if (d->drawn[lay.put[i].drawn - 1]->text && !d->drawn[lay.put[i].drawn - 1]->cells)
			put_within(d, d->drawn[lay.put[i].drawn - 1]->text, i, i + 1, 1);
}

/* all of it, again while what's in the way of the text isn't where it was the last time: a shape may be in that of what's before it */
static void placed(Doc *d)
{
	static Zone *was;
	static int cwas;
	nzone = d->ndrawn ? nzone : 0;
	for (int n = 0, more = 1; more && n < 6; n++) {
		int nwas = nzone;
		if (nwas > cwas)
			was = grown(was, (size_t)(cwas = nwas * 2) * sizeof *was);
		if (nwas)
			memcpy(was, zone, (size_t)nwas * sizeof *was);
		int k = 0;
		for (int i = 0; i < nzone; i++)
			if (!zone[i].below)
				zone[k++] = zone[i];
		nzone = k, k = 0;
		place_all(d);
		for (int i = 0; i < nzone; i++)   /* (those of paragraphs that aren't there now) */
			if (zone[i].p < d->text[BODY].n)
				zone[k++] = zone[i];
		nzone = k, more = nzone != nwas;
		for (int i = 0; i < nzone && !more; i++)
			more = zone[i].page != was[i].page || zone[i].p != was[i].p || fabsf(zone[i].x0 - was[i].x0) > 0.5f || fabsf(zone[i].x1 - was[i].x1) > 0.5f || fabsf(zone[i].y0 - was[i].y0) > 0.5f || fabsf(zone[i].y1 - was[i].y1) > 0.5f;
	}
}

void lay_out(Doc *d)
{
	if (lay.edits == d->edits)
		return;
	int was = lay.pages;
	notes_count(d);
	placed(d);
	if (lay.pages != was)   /* (what says how many there are) */
		placed(d);
	if (lay.nput > 1)
		qsort(lay.put, (size_t)lay.nput, sizeof *lay.put, lower);
	lay.edits = d->edits;
}

void lay_free(void)
{
	free(lay.body.spot), free(lay.body.box), free(lay.body.first), free(lay.put), free(lay.note);
	nzone = 0;
	memset(&lay, 0, sizeof lay);
	lay.edits = -1;
}

/* ---------- places ---------- */

const Put *lay_put(const Doc *d, int text)
{
	for (int i = 0; text >= TEXTS && i < lay.nput; i++)
		if (d->drawn[lay.put[i].drawn - 1]->text == text)
			return &lay.put[i];
	return NULL;
}

int lay_under(const Doc *d, int text)
{
	for (const Put *p; text >= TEXTS; text = p->text)
		if (!(p = lay_put(d, text)))
			return BODY;
	return text;
}

int margin_first(int text)
{
	int k = (text - HEADER) / 2;
	for (int i = 0; i < lay.pages && i < 3; i++)
		if (kind_of(i) == k)
			return i;
	return -1;
}

int put_on(const Doc *d, const Put *p, int page) { return p->page == page || (p->page < 0 && margin_text(d, p->text & 1 ? HEADER : FOOTER, page) == p->text); }

const Places *lay_at(Doc *d, int text, int page)
{
	static Places o;
	float w, h, x, y;
	if (text == BODY)
		return &lay.body;
	if (note_with(d, text)) {
		note_places(d, text, &o);
		return &o;
	}
	const Put *q = cells_of(d, drawn_with(d, text)) ? lay_put(d, text) : NULL;
	if (q) {
		int a = (int)(q - lay.put), z = a;
		while (z < lay.nput && lay.put[z].drawn == q->drawn)
			z++;
		parts_places(d, text, a, z, page, &o);
		return &o;
	}
	x = lay_left(d, text), y = lay_margin(d, text, &w, &h);
	(void)block(d, text, w, page, &o);
	for (int i = 0; i < o.nspot; i++)
		o.spot[i].page = page, o.spot[i].x += x, o.spot[i].y += y;
	for (int i = 0; i < o.nbox; i++)
		o.box[i].page = page, o.box[i].x += x, o.box[i].y += y;
	return &o;
}

float lay_left(const Doc *d, int text)
{
	const Put *p = lay_put(d, text);
	return text < TEXTS || note_with(d, text) ? (float)d->page.left : (p ? p->x : 0) + within((Doc *)d, drawn_with(d, text), 0).x;
}

int line_of(const Laid *l, int at, int end)
{
	int i = 0;
	while (i < l->nline - 1 && (at > l->line[i].to || (at == l->line[i].to && !end)))
		i++;
	return i;
}

void line_ends_at(const Para *p, const Laid *l, int at, int end, int *from, int *to)
{
	int n = line_of(l, at, end), e = l->line[n].to;
	if (n < l->nline - 1 && e > l->line[n].from && (p->t[e - 1] == ' ' || p->t[e - 1] == '\n'))
		e--;
	*from = l->line[n].from, *to = e;
}

static float piece_x(const Doc *d, const Para *p, const Piece *q, int at)
{
	const Look *k = &d->look[q->look];
	float w;
	if (at <= q->from)
		w = 0;
	else if (at >= q->to || q->kind == P_OBJECT || q->kind == P_TAB)
		w = q->w;
	else if (q->kind == P_SPACE)
		w = q->w * (float)(at - q->from) / (float)(q->to - q->from);
	else
		w = look_width(k, p->t + q->from, at - q->from);
	return q->level & 1 ? q->x + q->w - w : q->x + w;
}

float line_x(const Doc *d, const Para *p, const Laid *l, int line, int at)
{
	const Line *n = &l->line[line];
	const Set *s = &d->set[p->set];
	const Piece *best = NULL;
	for (int i = 0; i < n->npiece; i++) {
		const Piece *q = &l->piece[n->piece + i];
		if (at >= q->from && at < q->to)
			return piece_x(d, p, q, at);
		if (at == q->to && (!best || q->to > best->to))
			best = q;
	}
	if (best && !(best->kind == P_TAB && p->t[best->from] == '\n'))
		return piece_x(d, p, best, at);
	/* nothing on it: where text would begin */
	float a = (float)(l->rtl ? s->right : s->left) / 20, z = l->width - (float)(l->rtl ? s->left : s->right) / 20, f = line || *l->label ? 0 : (float)s->first / 20;
	return s->align == A_CENTER ? (a + z) / 2 : (s->align == A_END) != (l->rtl != 0) ? z - (l->rtl ? f : 0) : a + (l->rtl ? 0 : f);
}

int line_at(const Doc *d, const Para *p, const Laid *l, int line, float x)
{
	const Line *n = &l->line[line];
	const Piece *q = NULL;
	int end = n->to;
	if (line < l->nline - 1 && end > n->from && (p->t[end - 1] == ' ' || p->t[end - 1] == '\n'))   /* (not past the space it broke at: that's the next line's start) */
		end--;
	if (!n->npiece)
		return n->from;
	for (int i = 0; i < n->npiece; i++) {
		const Piece *k = &l->piece[n->piece + i];
		if (k->kind == P_TAB && p->t[k->from] == '\n')
			continue;
		if (!q || (x >= k->x && x >= q->x))
			q = k;
	}
	if (!q)
		return n->from;
	int at = q->from, best = at;
	float near = 1e9f;
	for (;;) {
		float dx = fabsf(piece_x(d, p, q, at) - x);
		if (dx < near)
			near = dx, best = at;
		else if (dx > near + 40)
			break;
		if (at >= q->to)
			break;
		at = q->kind == P_OBJECT ? q->to : on_char(p->t, q->to, at, 0);
	}
	return best > end ? end : best;
}

/* ---------- drawn ---------- */

static RGB paled(uint32_t c, float pale)
{
	RGB k = c == AUTO_COLOR ? (RGB){0, 0, 0} : (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c};
	if (pale > 0)
		k.r = (unsigned char)(k.r + (float)(255 - k.r) * pale), k.g = (unsigned char)(k.g + (float)(255 - k.g) * pale), k.b = (unsigned char)(k.b + (float)(255 - k.b) * pale);
	return k;
}

static uint32_t paler(uint32_t c, float pale)
{
	RGB k = paled(c, pale);
	return (uint32_t)k.r << 16 | (uint32_t)k.g << 8 | k.b;
}

extern const uint32_t *pic_pixels(Pic *p);

/* what's behind the words being drawn (a cell's fill, a paragraph's): those with no colour of their own are white on a dark one */
static uint32_t ground = AUTO_COLOR;
static int dark(uint32_t c) { return c != AUTO_COLOR && (c >> 16 & 255) * 77 + (c >> 8 & 255) * 151 + (c & 255) * 28 < 60 * 256; }
/* someone's changes, in their own colour: what they put in under a line, what they took out under one through it */
static uint32_t rev_ink(const Doc *d, uint16_t rev)
{
	static const uint32_t hue[] = {0xc00000, 0x1f5fbf, 0x2e7d32, 0x7b1fa2, 0xb35900, 0x00798c};
	return hue[d->rev[rev - 1].hue % 6];
}

static uint32_t ink(const Doc *d, const Look *l)
{
	return l->rev && l->rev <= d->nrev ? rev_ink(d, l->rev) : l->color != AUTO_COLOR ? l->color : l->link ? 0x0563c1 : dark(l->back != AUTO_COLOR ? l->back : ground) ? 0xffffff : AUTO_COLOR;
}

static int together = 1;                 /* (how many of the lines of a table in a cell are one under the other, from the one that's drawn) */
static int typing;                       /* (the text that's being typed in: a turned shape stands upright while its is) */
static void block_draw(Paper *pp, Doc *d, int text, float x, float y, float w, int page, float pale, float till);
static void part_draw(Paper *pp, Doc *d, int text, float x, float y, float w, float from, float to, int in, int page, float pale);

/* a shape, its corner at x, y, with what's written in it */
static void drawn_draw(Paper *pp, Doc *d, int drawn, float x, float y, int page, float pale)
{
	const Drawn *w = d->drawn[drawn - 1];
	Shape s = *w->s;
	const Within in = within(d, drawn, page);
	uint32_t under = ground;
	s.h = in.h;
	if (pale > 0) {
		s.fill.c = paler(s.fill.c, pale), s.line = s.line == AUTO_COLOR ? AUTO_COLOR : paler(s.line, pale);
		for (int i = 0; i < s.fill.nstop; i++)
			s.fill.stop[i].c = paler(s.fill.stop[i].c, pale);
	}
	paper_push(pp, x, y, 1, w->text && typing == w->text ? 0 : s.turn, s.w, s.h);
	if (w->kept)
		kept_draw(pp, d, d->kept[w->kept - 1], s.w, s.h);
	else
		shape_paint(pp, d, &s);
	if (s.fill.kind && s.fill.kind != PAINT_PIC && s.fill.clear < 50 && !geom_open(s.geom))
		ground = s.fill.kind == PAINT_SOLID || !s.fill.nstop ? w->s->fill.c : w->s->fill.stop[s.fill.nstop / 2].c;
	if (w->text)   /* (what doesn't go in it isn't seen, till it's typed in) */
		block_draw(pp, d, w->text, in.x, in.y, in.w, page, pale, s.fit == FIT_GROW || typing == w->text ? 1e9f : s.h);
	paper_pop(pp);
	ground = under;
}

/* the same of what isn't letters: a line under it, or one across */
static void rev_line(Paper *pp, const Doc *d, uint16_t rev, double x, double base, double w, double h, float pale)
{
	paper_fill(pp, x, rev_gone(d, rev) ? base - h / 2 - 0.75 : base + 1, w, 1.5, paled(rev_ink(d, rev), pale));
}

/* whether something in a line was put in or taken out, or the paragraph's end was, on its last */
static int rev_line_has(const Doc *d, const Para *p, const Laid *l, int line)
{
	int some = p->rev && line == l->nline - 1;
	for (int i = 0; i < l->line[line].npiece && !some; i++)
		some = d->look[l->piece[l->line[line].piece + i].look].rev;
	return some;
}

void lay_line_draw(Paper *pp, Doc *d, const Para *p, const Laid *l, int line, float x, float y, int page, float pale)
{
	const Line *n = &l->line[line];
	float base = y + n->asc;
	for (int i = 0; i < n->npiece; i++) {   /* (what's behind, first) */
		const Piece *q = &l->piece[n->piece + i];
		if (d->look[q->look].back != AUTO_COLOR && !(q->kind == P_TAB && p->t[q->from] == '\n')) {   /* (as tall as its own letters) */
			Face *f;
			double size, rise;
			look_face(&d->look[q->look], &f, &size, &rise);
			size = d->look[q->look].size / 2.0;
			paper_fill(pp, x + q->x, base - face_ascent(f, size), q->w, face_height(f, size), paled(d->look[q->look].back, pale));
		}
	}
	if (!line && *l->label) {
		Look k = d->look[p->nrun ? p->run[0].look : p->look];
		Face *f;
		double size, rise;
		k.flags &= (uint16_t)~(L_UNDER | L_STRIKE | L_SUP | L_SUB);
		look_face(&k, &f, &size, &rise);
		paper_text(pp, f, size, x + l->label_x, base, paled(ink(d, &k), pale), l->label, (int)strlen(l->label));
	}
	for (int i = 0; i < n->npiece; i++) {
		const Piece *q = &l->piece[n->piece + i];
		const Look *k = &d->look[q->look];
		const char *t = p->t + q->from;
		char up[1024];
		int len = q->to - q->from, u;
		Face *f;
		double size = 0, rise = 0;
		RGB c = paled(ink(d, k), pale);
		if (q->kind == P_TAB) {
			if (q->dots) {
				look_face(k, &f, &size, &rise);
				float dw = (float)face_width(f, size, ".", 1) * 1.6f;
				for (float at = ceilf((q->x + 2) / dw) * dw; at < q->x + q->w - dw; at += dw)
					paper_text(pp, f, size, x + at, base, c, ".", 1);
			}
		} else if (k->drawn && q->kind == P_OBJECT) {
			if (k->rev)
				rev_line(pp, d, k->rev, x + q->x, base, q->w, n->asc, pale);
			if (cells_of(d, k->drawn)) {   /* (a table in a cell: what this line is of it) */
				const Within in = within(d, k->drawn, page);
				int e = line;   /* (this line's part of it, and those with it) */
				while (l->cut && e + 1 < l->nline && e + 1 < line + together)
					e++;
				float from = l->cut ? n->skip : 0, to = l->cut ? l->line[e].skip + l->line[e].h : in.h;
				part_draw(pp, d, d->drawn[k->drawn - 1]->text, x + q->x + in.x, l->cut ? y : base - in.h, in.w, from, to, page, page, pale);
			} else if (k->drawn <= d->ndrawn && !floats(p, d->drawn[k->drawn - 1]))
				drawn_draw(pp, d, k->drawn, x + q->x, base - within(d, k->drawn, page).h, page, pale);
			continue;
		} else if (k->pic && q->kind == P_OBJECT) {
			Pic *im = &d->pic[k->pic - 1];
			const uint32_t *px = pic_pixels(im);
			if (px)
				paper_image(pp, x + q->x, base - k->ph / 20.0, k->pw / 20.0, k->ph / 20.0, px, im->w, im->h);
			else {
				double a = x + q->x, b = base - k->ph / 20.0, xy[] = {a, b, a + k->pw / 20.0, b, a + k->pw / 20.0, base, a, base};
				paper_lines(pp, xy, 4, 1, 0.75, paled(0xa0a0a0, pale));
			}
			if (k->rev)
				rev_line(pp, d, k->rev, x + q->x, base, q->w, k->ph / 20.0, pale);
			continue;
		} else {
			if (q->kind == P_OBJECT && k->field)
				len = said(d, k, page, up, sizeof up), t = up;
			look_face(k, &f, &size, &rise);
			if (is_small(k, t, len))
				size *= 0.8;
			static char caps[1024];
			if ((u = look_text(k, t, len, caps, sizeof caps)) >= 0)
				t = caps, len = u;
			paper_text(pp, f, size, x + q->x, base - rise, c, t, len);
		}
		const int put = k->rev && !rev_gone(d, k->rev), out = k->rev && !put;
		if ((k->flags & (L_UNDER | L_STRIKE) || k->link || k->rev) && !(q->kind == P_TAB && p->t[q->from] == '\n')) {
			double th = k->size / 2.0 / 16, w = q->w;
			if (i == n->npiece - 1 && q->kind == P_TEXT && !(q->level & 1))   /* (not under the spaces at its end) */
				for (int e = q->to; e > q->from && p->t[e - 1] == ' '; e--)
					w = look_width(k, p->t + q->from, e - 1 - q->from);
			th = th < 0.5 ? 0.5 : th;
			if (k->flags & L_UNDER || k->link || put)
				paper_fill(pp, x + q->x, base - rise + k->size / 2.0 * 0.1, w, th, c);
			if (k->flags & L_STRIKE || out)
				paper_fill(pp, x + q->x, base - rise - k->size / 2.0 * 0.27, w, th, c);
		}
		if (k->link && !paper_on_screen(pp))
			paper_link(pp, x + q->x, y, q->w, n->h, d->word[k->link]);
	}
}

static void behind(Paper *pp, const Set *s, float x, float y, float w, float h, int last, float pale)
{
	float a = (float)(s->rtl ? s->right : s->left) / 20, z = w - (float)(s->rtl ? s->left : s->right) / 20;
	if (s->fill != AUTO_COLOR)
		paper_fill(pp, x + a - 2, y, z - a + 4, h + 0.2, paled(s->fill, pale));
	if (s->rule != AUTO_COLOR && last)
		paper_fill(pp, x + a, y + h + 1, z - a, 0.75, paled(s->rule, pale));
}

/* the shapes with a place of their own that are with a text: those behind it, or those over it */
static void puts_draw(Paper *pp, Doc *d, int text, int page, int over, float pale)
{
	for (int i = 0; i < lay.nput; i++) {
		const Put *q = &lay.put[i];
		if (q->text == text && q->floats && (q->layer == 2) == over && put_on(d, q, page))
			drawn_draw(pp, d, q->drawn, q->x, q->y, page, pale);
	}
}

/* the tables' cells that are on a page, from x, y: what fills them; and (over: the text's drawn by then) their lines */
static void boxes_draw(Paper *pp, const Doc *d, const Places *o, int page, float x, float y, int over, float pale, int all)
{
	for (int i = 0; i < o->nbox; i++) {
		const Box *b = &o->box[i];
		if (b->page != page)
			continue;
		const Table *t = d->table[b->table - 1];
		const CellLook *c = cell_of(t, b->r, b->c);
		double x0 = x + b->x, y0 = y + b->y, x1 = x0 + b->w, y1 = y0 + b->h, w = t->line / 8.0;
		if (!over) {
			if (c->fill != AUTO_COLOR)
				paper_fill(pp, x0, y0, b->w, b->h, paled(c->fill, pale));
			continue;
		}
		RGB k = paled(t->line ? t->color : 0xc0c0c0, pale);
		int kind = LINE_SOLID;
		if (!t->line) {
			if (!paper_on_screen(pp) || !all)
				continue;
			w = 0.5, kind = LINE_DOTTED;   /* (there, but not printed) */
		}
		if (c->gone != 2)
			paper_line(pp, x0, y0, x1, y0, w, kind, k);
		int below = b->r + 1 < t->rows ? cell_of(t, b->r + 1, b->c)->gone == 2 : 0;
		if (!below || !b->last)
			paper_line(pp, x0, y1, x1, y1, w, kind, k);
		paper_line(pp, x0, y0, x0, y1, w, kind, k), paper_line(pp, x1, y0, x1, y1, w, kind, k);
	}
}

/* its lines that are on a page, from x, y; till: how far down */
static void spots_draw(Paper *pp, Doc *d, int text, const Places *o, int page, float x, float y, float pale, float till)
{
	uint32_t own = ground;
	for (int i = 0; i < o->nspot; i++) {   /* (all of them: a long row's cells go from page to page and back) */
		const Spot *s = &o->spot[i];
		if (s->page != page || y + s->y > till)
			continue;
		const Para *p = &d->text[text].p[s->p];
		const Laid *l = p->laid;
		const Set *set = &d->set[p->set];
		if (set->fill != AUTO_COLOR || set->rule != AUTO_COLOR)
			behind(pp, set, x + s->x, y + s->y, l->width, l->line[s->line].h, s->line == l->nline - 1, pale);
		const CellLook *c = p->table ? cell_of(d->table[p->table - 1], p->row, p->col) : NULL;
		if (d->nrev && text == BODY && rev_line_has(d, p, l, s->line))   /* (a bar beside it, in the margin) */
			paper_fill(pp, d->page.left > 24 ? d->page.left - 16 : 4, y + s->y, 0.75, l->line[s->line].h + 0.2, paled(0x606060, pale));
		ground = set->fill != AUTO_COLOR ? set->fill : c && c->fill != AUTO_COLOR ? c->fill : own;
		together = 1;
		while (l->cut && i + 1 < o->nspot && o->spot[i + 1].p == s->p && o->spot[i + 1].page == page && o->spot[i + 1].line == o->spot[i].line + 1)   /* (a table in a cell: all of it that's here at once) */
			together++, i++;
		lay_line_draw(pp, d, p, l, s->line, x + s->x, y + s->y, page, pale);
	}
	ground = own;
}

static int outlined = 1;                 /* (tables with no lines show where they are: not on a page that's shown as it prints) */
static void block_draw(Paper *pp, Doc *d, int text, float x, float y, float w, int page, float pale, float till)
{
	Places o = {0};
	(void)block(d, text, w, page, &o);
	writing += text >= TEXTS;
	boxes_draw(pp, d, &o, 0, x, y, 0, pale, outlined);
	for (int i = 0; i < o.nspot; i++)
		o.spot[i].page = page;
	spots_draw(pp, d, text, &o, page, x, y, pale, till);
	boxes_draw(pp, d, &o, 0, x, y, 1, pale, outlined);
	writing -= text >= TEXTS;
	places_free(&o);
}

/* what's from there to there of a text, down it, as it is laid out by itself (as if on the page in): at x, y */
static void part_draw(Paper *pp, Doc *d, int text, float x, float y, float w, float from, float to, int in, int page, float pale)
{
	Places o = {0};
	int n = 0;
	(void)block(d, text, w, in, &o);
	for (int k = 0; k < o.nspot; k++)
		o.spot[k].page = o.spot[k].y > from - 0.05f && o.spot[k].y < to - 0.05f ? page : -1;
	for (int k = 0; k < o.nbox; k++) {   /* (a row that goes on from one page to the next: as much of it as is here) */
		Box b = o.box[k];
		float a = b.y > from ? b.y : from, z = b.y + b.h < to ? b.y + b.h : to;
		if (z > a + 0.05f)
			b.last = b.y + b.h <= to + 0.05f, b.y = a, b.h = z - a, b.page = page, o.box[n++] = b;
	}
	o.nbox = n, y -= from;
	writing++;
	boxes_draw(pp, d, &o, page, x, y, 0, pale, outlined);
	spots_draw(pp, d, text, &o, page, x, y, pale, 1e9f);
	boxes_draw(pp, d, &o, page, x, y, 1, pale, outlined);
	writing--;
	places_free(&o);
}

/* a page's notes, each part under the line that parts them from the text, or the last: a longer one when they go on from the page before */
static void notes_draw(Paper *pp, Doc *d, int page, float pale)
{
	for (int i = 0; i < lay.nnote; i++) {
		const NotePart *q = &lay.note[i];
		if (q->page != page)
			continue;
		float x = (float)d->page.left, w = text_w(d);
		if (q->first)
			paper_fill(pp, x, q->y - RULE / 2.0, q->from > 0 || w < 144 ? w : 144, 0.5, paled(0x000000, pale));
		part_draw(pp, d, q->text, x, q->y, w, q->from, q->to, 0, page, pale);
	}
}

static void margin_draw(Paper *pp, Doc *d, int text, int page, int only)
{
	float w, h, y = lay_margin(d, text, &w, &h);
	float pale = only == BODY || (only > BODY && (only - HEADER) / 2 != (text - HEADER) / 2) ? 0.5f : 0;   /* (one that's typed in, and the other there is on its page, aren't) */
	puts_draw(pp, d, text, page, 0, pale);
	block_draw(pp, d, text, (float)d->page.left, y, w, page, pale, 1e9f);
	puts_draw(pp, d, text, page, 1, pale);
}

void lay_draw(Paper *pp, Doc *d, int page, int only)
{
	typing = only, outlined = only >= 0;
	only = only >= TEXTS ? lay_under(d, only) : only;
	float body = only > BODY ? 0.5f : 0;
	margin_draw(pp, d, margin_text(d, HEADER, page), page, only), margin_draw(pp, d, margin_text(d, FOOTER, page), page, only);
	puts_draw(pp, d, BODY, page, 0, body);
	boxes_draw(pp, d, &lay.body, page, 0, 0, 0, body, outlined);
	spots_draw(pp, d, BODY, &lay.body, page, 0, 0, body, 1e9f);
	boxes_draw(pp, d, &lay.body, page, 0, 0, 1, body, outlined);
	notes_draw(pp, d, page, body);
	puts_draw(pp, d, BODY, page, 1, body);
}
