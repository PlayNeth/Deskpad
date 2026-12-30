/* Paragraphs into lines (layin.h): their letters, their numbers, which way they go, and round what they go. */
#include "../../common/i18n.h"
#include "layin.h"

#include <fribidi.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wctype.h>

static char file_name[256], doc_title[256];

void lay_fields(const char *file, const char *title)
{
	snprintf(file_name, sizeof file_name, "%s", file), snprintf(doc_title, sizeof doc_title, "%s", title);
	lay.edits = -1, lay_names++;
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

int is_small(const Look *l, const char *s, int n)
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
int said(const Doc *d, const Look *l, int page, char *out, size_t n)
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
const Sized *sized;
int nsized;
int lay_writing;                      /* (what's being laid is what's written in a shape: how deep) */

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

Zone *zone;
int nzone, czone;
BodyAt body_of[3];               /* (a page's body, within what its header and footer take: with the usual ones, the first page's, the even ones') */
int first_own, even_own;          /* (there are such) */
int kind_of(int page) { return !page && first_own ? 1 : page & 1 && even_own ? 2 : 0; }
float top_of(int page) { return body_of[kind_of(page)].top; }
float foot_all(int page) { return body_of[kind_of(page)].foot; }

enum { GAPS = 8 };
typedef struct { float a, z; } Gap;
static int narrow(float w, float all) { return w < (all < 144 ? all / 2 : 72); }   /* (an inch at least: as Word has it) */

int in_way(const Zone *z, int page, float y, float h) { return (z->page == page || (z->page < 0 && kind_of(page) == z->kind)) && z->y0 < y + h - 0.05f && z->y1 > y + 0.05f; }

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

Flow lay_flow;                        /* (for the next one that's laid) */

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

Laid *para_lay(const Doc *d, const Para *p, float width, int page, const char *label)
{
	Flow f = lay_flow;
	Gap free_[GAPS + 1];
	int nfree = 0, in = 0, turn = 0;
	float skip = 0, tall = 0, height = 0;
	lay_flow.on = 0;
	const Set *s = &d->set[p->set];
	int fields = 0, rtl = levels(p, s->rtl);
	Laid head = {.width = width, .page = page, .pages = lay.pages, .names = lay_names, .rtl = rtl};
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
