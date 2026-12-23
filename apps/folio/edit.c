/* Marks, notes, forms and pages (edit.h). What a note or a box looks like is drawn as a page of its own by Works' paper, so its letters are
 * in the file, whatever the language, and taken in as a form the note shows. */
#include "edit.h"
#include "../../common/i18n.h"
#include "../../common/util.h"

#include <math.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define FACE "Liberation Sans"
static RGB rgb(uint32_t c) { return (RGB){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c}; }

static void *grown(void *p, size_t n)
{
	if (!(p = realloc(p, n ? n : 1)))
		abort();
	return p;
}

/* ---------- a run of drawing, in the file's own words ---------- */

typedef struct { char *p; size_t n, cap; } Ops_;
static void op(Ops_ *o, const char *fmt, ...)
{
	char t[256];
	va_list ap;
	va_start(ap, fmt);
	int k = vsnprintf(t, sizeof t, fmt, ap);
	va_end(ap);
	for (char *c = t; *c; c++)   /* (a point, whatever the country has) */
		if (*c == ',')
			*c = '.';
	k = k < (int)sizeof t ? k : (int)sizeof t - 1;
	if (o->n + (size_t)k + 1 > o->cap)
		o->p = grown(o->p, o->cap = (o->n + (size_t)k + 1) * 2);
	memcpy(o->p + o->n, t, (size_t)k + 1), o->n += (size_t)k;
}

static Obj rect_obj(Pdf *p, double a, double b, double c, double d)
{
	Obj r = pdf_marr();
	pdf_push(p, &r, pdf_mreal(fmin(a, c))), pdf_push(p, &r, pdf_mreal(fmin(b, d))), pdf_push(p, &r, pdf_mreal(fmax(a, c))), pdf_push(p, &r, pdf_mreal(fmax(b, d)));
	return r;
}

static Obj color_obj(Pdf *p, uint32_t c)
{
	Obj a = pdf_marr();
	for (int i = 16; i >= 0; i -= 8)
		pdf_push(p, &a, pdf_mreal((c >> i & 255) / 255.0));
	return a;
}

static int form_of(Pdf *p, const Ops_ *o, const double box[4], int multiply, double alpha)
{
	Obj f = pdf_mstream(p, o->p ? o->p : "", o->n), g = pdf_mdict(), gs = pdf_mdict(), r = pdf_mdict(), group = pdf_mdict();
	pdf_set(p, &f, "Type", pdf_mname(p, "XObject")), pdf_set(p, &f, "Subtype", pdf_mname(p, "Form"));
	pdf_set(p, &f, "BBox", rect_obj(p, box[0], box[1], box[2], box[3]));
	if (multiply || alpha < 1) {
		if (multiply)
			pdf_set(p, &g, "BM", pdf_mname(p, "Multiply"));
		pdf_set(p, &g, "ca", pdf_mreal(alpha)), pdf_set(p, &g, "CA", pdf_mreal(alpha));
		pdf_set(p, &gs, "G", g), pdf_set(p, &r, "ExtGState", gs);
		pdf_set(p, &group, "S", pdf_mname(p, "Transparency")), pdf_set(p, &f, "Group", group);
	}
	pdf_set(p, &f, "Resources", r);
	return pdf_new(p, f);
}

/* ---------- drawn on paper, and taken in ---------- */

static Pdf *papered(double w, double h, void (*draw)(Paper *, void *), void *arg)
{
	char t[64];
	snprintf(t, sizeof t, "/tmp/deskpad-folio-XXXXXX");
	int fd = mkstemp(t);
	if (fd < 0)
		return NULL;
	close(fd);
	Paper *pp = paper_pdf(t, "", "");
	Pdf *q = NULL;
	if (pp) {
		paper_page(pp, w, h), draw(pp, arg);
		FILE *f = paper_done(pp) == 0 ? fopen(t, "re") : NULL;
		if (f) {
			fseek(f, 0, SEEK_END);
			long n = ftell(f);
			uint8_t *d = grown(NULL, (size_t)n + 1);
			rewind(f);
			if (fread(d, 1, (size_t)n, f) == (size_t)n)
				q = pdf_open(d, (size_t)n, NULL, NULL);
			fclose(f), free(d);
		}
	}
	unlink(t);
	return q;
}

static int form_papered(Pdf *p, double w, double h, void (*draw)(Paper *, void *), void *arg)
{
	Pdf *q = papered(w, h, draw, arg);
	if (!q)
		return 0;
	Obj *g = pdf_obj(q, pdf_page(q, 0)->num), *c = pdf_at(q, g, "Contents");
	size_t n = 0;
	uint8_t *d = pdf_unpacked(q, c->t == P_ARR ? pdf_nth(q, c, 0) : c, &n);
	Obj f = pdf_mstream(p, d ? d : (uint8_t *)"", n);
	free(d);
	pdf_set(p, &f, "Type", pdf_mname(p, "XObject")), pdf_set(p, &f, "Subtype", pdf_mname(p, "Form"));
	pdf_set(p, &f, "BBox", rect_obj(p, 0, 0, w, h));
	pdf_set(p, &f, "Resources", pdf_bring(p, q, pdf_at(q, g, "Resources")));
	pdf_import_done(p), pdf_free(q);
	return pdf_new(p, f);
}

/* ---------- notes ---------- */

static const char *const subtype[N_KINDS] = {"Highlight", "Underline", "StrikeOut", "Ink", "Text", "FreeText", "Stamp", ""};

static Area seen(const PdfPage *g, const double r[4])
{
	double x0, y0, x1, y1;
	pdf_from_page(g, r[0], r[1], &x0, &y0), pdf_from_page(g, r[2], r[3], &x1, &y1);
	return (Area){fmin(x0, x1), fmin(y0, y1), fabs(x1 - x0), fabs(y1 - y0)};
}
static void own_rect(const PdfPage *g, Area a, double r[4])
{
	double x0, y0, x1, y1;
	pdf_to_page(g, a.x, a.y, &x0, &y0), pdf_to_page(g, a.x + a.w, a.y + a.h, &x1, &y1);
	r[0] = fmin(x0, x1), r[1] = fmin(y0, y1), r[2] = fmax(x0, x1), r[3] = fmax(y0, y1);
}

static uint32_t color_from(Pdf *p, Obj *a, uint32_t other)
{
	double v[4] = {0};
	if (a->t != P_ARR || !a->n || a->n > 4)
		return other;
	for (int i = 0; i < a->n; i++)
		v[i] = fmin(fmax(pdf_num(pdf_nth(p, a, i), 0), 0), 1);
	if (a->n == 1)
		v[1] = v[2] = v[0];
	else if (a->n == 4)
		for (int i = 0; i < 3; i++)
			v[i] = (1 - v[i]) * (1 - v[3]);
	return (uint32_t)lround(v[0] * 255) << 16 | (uint32_t)lround(v[1] * 255) << 8 | (uint32_t)lround(v[2] * 255);
}

static void appearance(const char *s, double *size, uint32_t *color)   /* ("/Helv 12 Tf 1 0 0 rg") */
{
	double v[8];
	int n = 0;
	while (*s) {
		while (*s == ' ' || *s == '\n' || *s == '\r' || *s == '\t')
			s++;
		size_t k = strcspn(s, " \n\r\t");
		if (!k)
			break;
		char t[40];
		snprintf(t, sizeof t, "%.*s", (int)(k < 39 ? k : 39), s);
		int neg = t[0] == '-', i = neg;
		if ((t[i] >= '0' && t[i] <= '9') || t[i] == '.') {
			double r = 0, f = 1;
			for (; t[i] >= '0' && t[i] <= '9'; i++) r = r * 10 + t[i] - '0';
			for (i += t[i] == '.'; t[i] >= '0' && t[i] <= '9'; i++) r += (t[i] - '0') * (f /= 10);
			if (n == 8)
				memmove(v, v + 1, 7 * sizeof *v), n--;
			v[n++] = neg ? -r : r;
		} else {
			if (!strcmp(t, "Tf") && n)
				*size = fabs(v[n - 1]);
			else if (!strcmp(t, "rg") && n >= 3)
				*color = (uint32_t)lround(fmin(fmax(v[n - 3], 0), 1) * 255) << 16 | (uint32_t)lround(fmin(fmax(v[n - 2], 0), 1) * 255) << 8 | (uint32_t)lround(fmin(fmax(v[n - 1], 0), 1) * 255);
			else if (!strcmp(t, "g") && n)
				*color = (uint32_t)lround(fmin(fmax(v[n - 1], 0), 1) * 255) * 0x10101u;
			if (*t != '/')
				n = 0;
		}
		s += k;
	}
}

static Obj *annots(Pdf *p, int page) { return pdf_at(p, pdf_obj(p, pdf_page(p, page)->num), "Annots"); }

Note *notes_on(Pdf *p, int page, int *n)
{
	Obj *a = annots(p, page);
	const PdfPage *g = pdf_page(p, page);
	Note *l = NULL;
	*n = 0;
	for (int i = 0; a->t == P_ARR && i < a->n && i < 20000; i++) {
		if (a->v[i].t != P_REF)
			continue;
		Obj *o = pdf_is(p, &a->v[i]), *s = pdf_at(p, o, "Subtype");
		double r[4];
		int k = 0;
		while (k < N_OTHER && !pdf_name_is(s, subtype[k]))
			k++;
		if (o->t != P_DICT || !pdf_rect(p, pdf_at(p, o, "Rect"), r) || pdf_name_is(s, "Link") || pdf_name_is(s, "Widget") || pdf_name_is(s, "Popup") || (pdf_int(pdf_at(p, o, "F"), 0) & 2))
			continue;
		l = grown(l, (size_t)(*n + 1) * sizeof *l);
		Note *t = &l[(*n)++];
		*t = (Note){.num = a->v[i].ref.num, .kind = k, .page = page, .at = seen(g, r), .color = color_from(p, pdf_at(p, o, "C"), 0xffd84a), .size = 12};
		t->text = pdf_text(pdf_at(p, o, "Contents")), t->who = pdf_text(pdf_at(p, o, "T")), t->when = pdf_text(pdf_at(p, o, "M"));
		if (k == N_TEXT) {
			Obj *da = pdf_at(p, o, "DA");
			t->color = 0;
			if (da->t == P_STR)
				appearance(da->s, &t->size, &t->color);
		}
		if (k == N_INK)
			t->size = pdf_num(pdf_at(p, pdf_at(p, o, "BS"), "W"), 1);
		Obj *q = pdf_at(p, o, "QuadPoints");
		for (int j = 0; k <= N_STRIKE && q->t == P_ARR && j + 8 <= q->n; j += 8) {
			double b[4] = {1e9, 1e9, -1e9, -1e9};
			for (int m = 0; m < 8; m += 2) {
				double x = pdf_num(pdf_nth(p, q, j + m), 0), y = pdf_num(pdf_nth(p, q, j + m + 1), 0);
				b[0] = fmin(b[0], x), b[1] = fmin(b[1], y), b[2] = fmax(b[2], x), b[3] = fmax(b[3], y);
			}
			t->part = grown(t->part, (size_t)(t->nparts + 1) * sizeof *t->part), t->part[t->nparts++] = seen(g, b);
		}
	}
	return l;
}
void notes_free(Note *l, int n)
{
	for (int i = 0; i < n; i++)
		free(l[i].part), free(l[i].text), free(l[i].who), free(l[i].when);
	free(l);
}

static void now_(char *t, size_t n)
{
	time_t s = time(NULL);
	struct tm m;
	gmtime_r(&s, &m);
	strftime(t, n, "D:%Y%m%d%H%M%SZ", &m);
}

static Obj note_begun(Pdf *p, int page, int kind, const double r[4], uint32_t color, const char *text)
{
	static int count;
	char t[80], who[128] = "";
	struct passwd *u = getpwuid(getuid());
	Obj o = pdf_mdict();
	if (u) {
		setf(who, sizeof who, "%s", u->pw_gecos && *u->pw_gecos && *u->pw_gecos != ',' ? u->pw_gecos : u->pw_name);
		who[strcspn(who, ",")] = 0;
	}
	pdf_set(p, &o, "Type", pdf_mname(p, "Annot")), pdf_set(p, &o, "Subtype", pdf_mname(p, subtype[kind]));
	pdf_set(p, &o, "Rect", rect_obj(p, r[0], r[1], r[2], r[3]));
	pdf_set(p, &o, "F", pdf_mint(4)), pdf_set(p, &o, "P", pdf_mref(pdf_page(p, page)->num));
	if (kind != N_STAMP && kind != N_TEXT)   /* (a text's would be what's behind it) */
		pdf_set(p, &o, "C", color_obj(p, color));
	if (text && *text)
		pdf_set(p, &o, "Contents", pdf_mtext(p, text));
	pdf_set(p, &o, "T", pdf_mtext(p, who));
	now_(t, sizeof t), pdf_set(p, &o, "M", pdf_mstr(p, t, strlen(t))), pdf_set(p, &o, "CreationDate", pdf_mstr(p, t, strlen(t)));
	snprintf(t, sizeof t, "deskpad-%lx-%x-%d", (long)time(NULL), (unsigned)getpid(), ++count), pdf_set(p, &o, "NM", pdf_mstr(p, t, strlen(t)));
	return o;
}

static void shows(Pdf *p, Obj *o, int form)
{
	Obj ap = pdf_mdict();
	pdf_set(p, &ap, "N", pdf_mref(form)), pdf_set(p, o, "AP", ap);
}

static int note_ended(Pdf *p, int page, Obj o, const char *what)   /* (on its page, and written) */
{
	int num = pdf_new(p, o), pg = pdf_page(p, page)->num;
	Obj *raw = pdf_raw(p, pdf_obj(p, pg), "Annots"), *a = pdf_is(p, raw);
	if (a->t == P_ARR && raw->t == P_REF)
		pdf_push(p, pdf_touch(p, raw->ref.num), pdf_mref(num));
	else if (a->t == P_ARR)
		pdf_touch(p, pg), pdf_push(p, a, pdf_mref(num));
	else {
		Obj l = pdf_marr();
		pdf_push(p, &l, pdf_mref(num)), pdf_set(p, pdf_touch(p, pg), "Annots", l);
	}
	return pdf_commit(p, what) ? num : 0;
}

static void band(Ops_ *o, const PdfPage *g, double x0, double y0, double x1, double y1)   /* (a box as it's seen, filled) */
{
	double r[4];
	own_rect(g, (Area){x0, y0, x1 - x0, y1 - y0}, r);
	op(o, "%.3f %.3f %.3f %.3f re\n", r[0], r[1], r[2] - r[0], r[3] - r[1]);
}

static int mark_form(Pdf *p, const PdfPage *g, int kind, const Area *q, int n, uint32_t color, double r[4])
{
	Ops_ o = {0};
	if (kind == N_HIGHLIGHT)
		op(&o, "/G gs\n");
	op(&o, "%.4f %.4f %.4f rg\n", (color >> 16 & 255) / 255.0, (color >> 8 & 255) / 255.0, (color & 255) / 255.0);
	for (int i = 0; i < n; i++) {
		double t = fmax(q[i].h * 0.07, 0.6);
		if (kind == N_HIGHLIGHT)
			band(&o, g, q[i].x, q[i].y, q[i].x + q[i].w, q[i].y + q[i].h);
		else if (kind == N_UNDERLINE)
			band(&o, g, q[i].x, q[i].y + q[i].h * 0.92 - t / 2, q[i].x + q[i].w, q[i].y + q[i].h * 0.92 + t / 2);
		else
			band(&o, g, q[i].x, q[i].y + q[i].h * 0.56 - t / 2, q[i].x + q[i].w, q[i].y + q[i].h * 0.56 + t / 2);
	}
	op(&o, "f\n");
	int f = form_of(p, &o, r, kind == N_HIGHLIGHT, 1);
	free(o.p);
	return f;
}

int note_mark(Pdf *p, int page, int kind, const Area *q, int n, uint32_t color, const char *text)
{
	const PdfPage *g = pdf_page(p, page);
	double r[4] = {1e9, 1e9, -1e9, -1e9}, b[4];
	Obj quads = pdf_marr();
	if (n < 1)
		return 0;
	for (int i = 0; i < n; i++) {
		double c[4][2] = {{q[i].x, q[i].y}, {q[i].x + q[i].w, q[i].y}, {q[i].x, q[i].y + q[i].h}, {q[i].x + q[i].w, q[i].y + q[i].h}};
		for (int k = 0; k < 4; k++) {
			double x, y;
			pdf_to_page(g, c[k][0], c[k][1], &x, &y);
			pdf_push(p, &quads, pdf_mreal(x)), pdf_push(p, &quads, pdf_mreal(y));
		}
		own_rect(g, q[i], b);
		r[0] = fmin(r[0], b[0]), r[1] = fmin(r[1], b[1]), r[2] = fmax(r[2], b[2]), r[3] = fmax(r[3], b[3]);
	}
	Obj o = note_begun(p, page, kind, r, color, text);
	pdf_set(p, &o, "QuadPoints", quads);
	shows(p, &o, mark_form(p, g, kind, q, n, color, r));
	return note_ended(p, page, o, kind == N_HIGHLIGHT ? _("Highlight") : kind == N_UNDERLINE ? _("Underline") : _("Strikethrough"));
}

static int ink_form(Pdf *p, Obj *list, double width, uint32_t color, int marker, double r[4])
{
	Ops_ o = {0};
	r[0] = r[1] = 1e9, r[2] = r[3] = -1e9;
	if (marker)
		op(&o, "/G gs\n");
	op(&o, "%.4f %.4f %.4f RG %.3f w 1 J 1 j\n", (color >> 16 & 255) / 255.0, (color >> 8 & 255) / 255.0, (color & 255) / 255.0, width);
	for (int i = 0; i < list->n; i++) {
		Obj *s = pdf_nth(p, list, i);
		int n = s->t == P_ARR ? s->n / 2 : 0;
		double px = 0, py = 0;
		for (int k = 0; k < n; k++) {
			double x = pdf_num(pdf_nth(p, s, 2 * k), 0), y = pdf_num(pdf_nth(p, s, 2 * k + 1), 0);
			r[0] = fmin(r[0], x), r[1] = fmin(r[1], y), r[2] = fmax(r[2], x), r[3] = fmax(r[3], y);
			if (!k)
				op(&o, "%.3f %.3f m\n", x, y);
			if (k && k + 1 < n) {   /* (a curve through the middles, each place pulling at it) */
				double mx = (x + pdf_num(pdf_nth(p, s, 2 * k + 2), 0)) / 2, my = (y + pdf_num(pdf_nth(p, s, 2 * k + 3), 0)) / 2;
				op(&o, "%.3f %.3f %.3f %.3f %.3f %.3f c\n", px + (x - px) * 2 / 3, py + (y - py) * 2 / 3, mx + (x - mx) * 2 / 3, my + (y - my) * 2 / 3, mx, my);
				px = mx, py = my;
			} else {
				if (k || n == 1)
					op(&o, "%.3f %.3f l\n", x, y);
				px = x, py = y;
			}
		}
		op(&o, "S\n");
	}
	double m = width / 2 + 1;
	r[0] -= m, r[1] -= m, r[2] += m, r[3] += m;
	int f = form_of(p, &o, r, marker, marker ? 0.55 : 1);
	free(o.p);
	return f;
}

int note_ink(Pdf *p, int page, double *const *xy, const int *n, int strokes, double width, uint32_t color, int marker)
{
	const PdfPage *g = pdf_page(p, page);
	Obj list = pdf_marr(), bs = pdf_mdict();
	for (int i = 0; i < strokes; i++) {
		Obj s = pdf_marr();
		for (int k = 0; k < n[i]; k++) {
			double x, y;
			pdf_to_page(g, xy[i][2 * k], xy[i][2 * k + 1], &x, &y);
			pdf_push(p, &s, pdf_mreal(x)), pdf_push(p, &s, pdf_mreal(y));
		}
		if (n[i])
			pdf_push(p, &list, s);
	}
	if (!list.n)
		return 0;
	double r[4];
	int f = ink_form(p, &list, width, color, marker, r);
	Obj o = note_begun(p, page, N_INK, r, color, NULL);
	pdf_set(p, &bs, "W", pdf_mreal(width)), pdf_set(p, &o, "BS", bs), pdf_set(p, &o, "InkList", list);
	if (marker)
		pdf_set(p, &o, "CA", pdf_mreal(0.55));
	shows(p, &o, f);
	return note_ended(p, page, o, _("Drawing"));
}

enum { NOTE_W = 20 };
static int note_form(Pdf *p, uint32_t c)   /* (a leaf of paper, its corner turned) */
{
	static const double box[4] = {0, 0, NOTE_W, NOTE_W};
	Ops_ o = {0};
	double r = (c >> 16 & 255) / 255.0, g = (c >> 8 & 255) / 255.0, b = (c & 255) / 255.0;
	op(&o, "%.3f %.3f %.3f rg 0.35 0.35 0.35 RG 0.8 w\n1.5 1.5 m 18.5 1.5 l 18.5 12.5 l 12.5 18.5 l 1.5 18.5 l h B\n", r, g, b);
	op(&o, "1 1 1 rg 12.5 18.5 m 12.5 12.5 l 18.5 12.5 l h B\n0.5 w 4.5 14.5 m 10 14.5 l 4.5 11 m 10 11 l 4.5 7.8 m 15.5 7.8 l 4.5 4.8 m 15.5 4.8 l S\n");
	int f = form_of(p, &o, box, 0, 1);
	free(o.p);
	return f;
}

int note_note(Pdf *p, int page, double x, double y, const char *text, uint32_t color)
{
	double r[4], w, h;
	pdf_page_size(pdf_page(p, page), &w, &h);
	x = fmin(fmax(x, 0), w - NOTE_W), y = fmin(fmax(y, 0), h - NOTE_W);
	own_rect(pdf_page(p, page), (Area){x, y, NOTE_W, NOTE_W}, r);
	Obj o = note_begun(p, page, N_NOTE, r, color, text);
	pdf_set(p, &o, "Name", pdf_mname(p, "Note"));
	shows(p, &o, note_form(p, color));
	return note_ended(p, page, o, _("Note"));
}

/* a text put on a page */
typedef struct { const char *text; double size, w, h; uint32_t color; int align, one, comb; const char *border, *back; uint32_t line, fill; double line_w; } Words;

static double words_on(Paper *pp, const Words *q)   /* (pp NULL: how tall it is) */
{
	Face *f = face_of(FACE, 0, 0);
	double step = q->size * 1.17, asc = face_ascent(f, q->size), y = 2;
	const char *s = q->text;
	if (q->one)
		y = (q->h - face_height(f, q->size)) / 2;
	while (*s || s == q->text) {
		int len = (int)strcspn(s, "\n"), k = q->one ? len : face_fit(f, q->size, s, len, q->w - 4);
		k = k < 1 && len ? 1 : k;
		while (k < len && ((unsigned char)s[k] & 0xc0) == 0x80)
			k++;
		int e = k;
		while (e && s[e - 1] == ' ')
			e--;
		double w = face_width(f, q->size, s, e), x = q->align == 1 ? (q->w - w) / 2 : q->align == 2 ? q->w - 2 - w : 2;
		if (pp && q->comb > 0) {
			double cell = q->w / q->comb;
			int at = 0;
			for (int i = 0; i < e && at < q->comb; at++) {
				int m = 1;
				while (i + m < e && ((unsigned char)s[i + m] & 0xc0) == 0x80)
					m++;
				paper_text(pp, f, q->size, at * cell + (cell - face_width(f, q->size, s + i, m)) / 2, y + asc, rgb(q->color), s + i, m), i += m;
			}
		} else if (pp && e)
			paper_text(pp, f, q->size, x, y + asc, rgb(q->color), s, e);
		y += step, s += k;
		while (*s == ' ' && k < len)
			s++;
		if (*s == '\n')
			s++;
		if (!*s || q->one)
			break;
	}
	return y + 2;
}
static void words_draw(Paper *pp, void *arg)
{
	const Words *q = arg;
	if (q->back)
		paper_fill(pp, 0, 0, q->w, q->h, rgb(q->fill));
	if (q->border && q->line_w > 0) {
		double l = q->line_w / 2, b[8] = {l, l, q->w - l, l, q->w - l, q->h - l, l, q->h - l};
		paper_lines(pp, b, 4, 1, q->line_w, rgb(q->line));
	}
	(void)words_on(pp, q);
}
double text_height(const char *text, double size, double w) { return words_on(NULL, &(Words){.text = text, .size = size, .w = w}); }

static void turned_form(Pdf *p, int form, const PdfPage *g, double w, double h)   /* (upright on a page that's turned) */
{
	if (!g->turn)
		return;
	static const double m[4][4] = {{1, 0, 0, 1}, {0, 1, -1, 0}, {-1, 0, 0, -1}, {0, -1, 1, 0}};
	Obj a = pdf_marr();
	for (int i = 0; i < 4; i++)
		pdf_push(p, &a, pdf_mint((long long)m[g->turn / 90][i]));
	pdf_push(p, &a, pdf_mint(0)), pdf_push(p, &a, pdf_mint(0));
	pdf_set(p, pdf_touch(p, form), "Matrix", a);
	(void)w, (void)h;
}

static void text_shown(Pdf *p, Obj *o, const PdfPage *g, Area at, const char *text, double size, uint32_t color)
{
	char t[120];
	Words q = {.text = text, .size = size, .w = at.w, .h = at.h, .color = color};
	int f = form_papered(p, at.w, at.h, words_draw, &q);
	turned_form(p, f, g, at.w, at.h);
	snprintf(t, sizeof t, "/Helv %.2f Tf %.4f %.4f %.4f rg", size, (color >> 16 & 255) / 255.0, (color >> 8 & 255) / 255.0, (color & 255) / 255.0);
	for (char *c = t; *c; c++)
		*c = *c == ',' ? '.' : *c;
	pdf_set(p, o, "DA", pdf_mstr(p, t, strlen(t)));
	shows(p, o, f);
}

int note_text(Pdf *p, int page, Area at, const char *text, double size, uint32_t color)
{
	const PdfPage *g = pdf_page(p, page);
	double r[4];
	Obj bs = pdf_mdict();
	at.w = fmax(at.w, 12), at.h = fmax(at.h, text_height(text, size, at.w));
	own_rect(g, at, r);
	Obj o = note_begun(p, page, N_TEXT, r, color, text);
	pdf_set(p, &bs, "W", pdf_mint(0)), pdf_set(p, &o, "BS", bs);
	text_shown(p, &o, g, at, text, size, color);
	return note_ended(p, page, o, _("Text"));
}

typedef struct { const uint32_t *px; int w, h; double pw, ph, x, y, dw, dh; } Shown;
static void picture_draw(Paper *pp, void *arg)
{
	const Shown *q = arg;
	paper_image(pp, q->x, q->y, q->dw, q->dh, q->px, q->w, q->h);
}

int note_picture(Pdf *p, int page, Area at, const uint32_t *argb, int w, int h)
{
	const PdfPage *g = pdf_page(p, page);
	double r[4];
	Shown q = {argb, w, h, at.w, at.h, 0, 0, at.w, at.h};
	int f = form_papered(p, at.w, at.h, picture_draw, &q);
	if (!f)
		return 0;
	turned_form(p, f, g, at.w, at.h);
	own_rect(g, at, r);
	Obj o = note_begun(p, page, N_STAMP, r, 0, NULL);
	shows(p, &o, f);
	return note_ended(p, page, o, _("Picture"));
}

static void touched(Pdf *p, int num)
{
	char t[40];
	now_(t, sizeof t), pdf_set(p, pdf_touch(p, num), "M", pdf_mstr(p, t, strlen(t)));
}

static int kind_of(Pdf *p, Obj *o)
{
	int k = 0;
	while (k < N_OTHER && !pdf_name_is(pdf_at(p, o, "Subtype"), subtype[k]))
		k++;
	return k;
}

static int page_of(Pdf *p, int num)
{
	Obj *g = pdf_raw(p, pdf_obj(p, num), "P");
	int i = g && g->t == P_REF ? pdf_page_of(p, g->ref.num) : -1;
	for (int k = 0; i < 0 && k < pdf_pages(p); k++) {   /* (it needn't say) */
		Obj *a = annots(p, k);
		for (int j = 0; a->t == P_ARR && j < a->n; j++)
			if (a->v[j].t == P_REF && a->v[j].ref.num == num)
				i = k;
	}
	return i;
}

int note_words(Pdf *p, int num, const char *text)
{
	Obj *o = pdf_touch(p, num);
	int page = page_of(p, num);
	pdf_set(p, o, "Contents", pdf_mtext(p, text)), pdf_unset(o, "RC");
	touched(p, num);
	if (kind_of(p, o) == N_TEXT && page >= 0) {
		const PdfPage *g = pdf_page(p, page);
		double r[4], size = 12;
		uint32_t c = 0;
		Obj *da = pdf_at(p, o, "DA");
		if (da->t == P_STR)
			appearance(da->s, &size, &c);
		size = size > 0 ? size : 12;
		if (pdf_rect(p, pdf_at(p, o, "Rect"), r)) {
			Area at = seen(g, r);
			at.h = text_height(text, size, at.w);
			own_rect(g, at, r), pdf_set(p, o, "Rect", rect_obj(p, r[0], r[1], r[2], r[3]));
			pdf_unset(o, "RD"), text_shown(p, o, g, at, text, size, c);
		}
	}
	return pdf_commit(p, kind_of(p, o) == N_TEXT ? _("Text") : _("Note"));
}

int note_color(Pdf *p, int page, int num, uint32_t color)
{
	Obj *o = pdf_touch(p, num);
	const PdfPage *g = pdf_page(p, page);
	int k = kind_of(p, o), n;
	Note *l = notes_on(p, page, &n);
	touched(p, num);
	if (k != N_TEXT)
		pdf_set(p, o, "C", color_obj(p, color));
	for (int i = 0; i < n; i++)
		if (l[i].num == num) {
			double r[4];
			pdf_rect(p, pdf_at(p, o, "Rect"), r);
			if (k <= N_STRIKE && l[i].nparts)
				shows(p, o, mark_form(p, g, k, l[i].part, l[i].nparts, color, r));
			else if (k == N_INK)
				shows(p, o, ink_form(p, pdf_at(p, o, "InkList"), l[i].size, color, pdf_num(pdf_at(p, o, "CA"), 1) < 1, r));
			else if (k == N_NOTE)
				shows(p, o, note_form(p, color));
			else if (k == N_TEXT)
				text_shown(p, o, g, l[i].at, l[i].text, l[i].size > 0 ? l[i].size : 12, color);
		}
	notes_free(l, n);
	return pdf_commit(p, _("Color"));
}

static void shifted(Pdf *p, Obj *a, const double from[4], const double to[4])
{
	double kx = from[2] - from[0] > 0.01 ? (to[2] - to[0]) / (from[2] - from[0]) : 1, ky = from[3] - from[1] > 0.01 ? (to[3] - to[1]) / (from[3] - from[1]) : 1;
	for (int i = 0; a->t == P_ARR && i < a->n; i++) {
		if (a->v[i].t == P_ARR)
			shifted(p, &a->v[i], from, to);
		else {
			double v = pdf_num(pdf_nth(p, a, i), 0);
			a->v[i] = pdf_mreal(i & 1 ? to[1] + (v - from[1]) * ky : to[0] + (v - from[0]) * kx);
		}
	}
}

int note_move(Pdf *p, int page, int num, Area at)
{
	Obj *o = pdf_touch(p, num);
	const PdfPage *g = pdf_page(p, page);
	double was[4], r[4];
	if (!pdf_rect(p, pdf_at(p, o, "Rect"), was))
		return 0;
	Area had = seen(g, was);
	own_rect(g, at, r);
	int k = kind_of(p, o);
	if (k == N_TEXT && fabs(had.w - at.w) + fabs(had.h - at.h) > 0.1) {   /* (another width: other lines) */
		double size = 12;
		uint32_t c = 0;
		Obj *da = pdf_at(p, o, "DA");
		char *t = pdf_text(pdf_at(p, o, "Contents"));
		if (da->t == P_STR)
			appearance(da->s, &size, &c);
		size = size > 0 ? size : 12;
		at.h = fmax(at.h, text_height(t, size, at.w));
		own_rect(g, at, r), pdf_unset(o, "RD"), text_shown(p, o, g, at, t, size, c);
		free(t);
	}
	static const char *const places[] = {"QuadPoints", "InkList", "L", "Vertices", "CL"};
	for (int i = 0; i < 5; i++) {
		Obj *a = pdf_raw(p, o, places[i]);
		if (a && a->t == P_REF)
			a = pdf_touch(p, a->ref.num);
		if (a)
			shifted(p, a, was, r);
	}
	pdf_set(p, o, "Rect", rect_obj(p, r[0], r[1], r[2], r[3]));
	touched(p, num);
	return pdf_commit(p, _("Move"));
}

int note_delete(Pdf *p, int page, int num)
{
	int pg = pdf_page(p, page)->num;
	Obj *raw = pdf_raw(p, pdf_obj(p, pg), "Annots"), *a = raw && raw->t == P_REF ? pdf_touch(p, raw->ref.num) : raw, *pop = pdf_raw(p, pdf_obj(p, num), "Popup");
	int popup = pop && pop->t == P_REF ? pop->ref.num : 0, k = 0;
	if (!a || a->t != P_ARR)
		return 0;
	pdf_touch(p, pg);
	for (int i = 0; i < a->n; i++) {
		Obj *irt = pdf_raw(p, &a->v[i], "IRT");   /* (what was said in answer to it goes with it) */
		int it = a->v[i].t == P_REF ? a->v[i].ref.num : 0;
		if (it != num && (!popup || it != popup) && !(irt && irt->t == P_REF && irt->ref.num == num))
			a->v[k++] = a->v[i];
	}
	a->n = k;
	return pdf_commit(p, _("Delete"));
}

/* ---------- forms ---------- */

static Obj *inherited(Pdf *p, Obj *o, const char *key, int *where)   /* (a box's own, or the field's above it) */
{
	Obj *raw = NULL;
	for (int i = 0; i < 20 && o->t == P_DICT; i++) {
		Obj *v = pdf_at(p, o, key), *up = pdf_raw(p, o, "Parent");
		if (v->t != P_NULL) {
			if (where)
				*where = raw && raw->t == P_REF ? raw->ref.num : 0;
			return v;
		}
		raw = up, o = pdf_is(p, up);
	}
	return pdf_is(p, NULL);
}

static char *joined(Pdf *p, Obj *o)
{
	char *name = strdup("");
	for (int i = 0; i < 20 && o->t == P_DICT; i++, o = pdf_at(p, o, "Parent")) {
		Obj *t = pdf_at(p, o, "T");
		if (t->t != P_STR)
			continue;
		char *a = pdf_text(t), *b = grown(NULL, strlen(a) + strlen(name) + 2);
		sprintf(b, "%s%s%s", a, *name ? "." : "", name);
		free(a), free(name), name = b;
	}
	return name;
}

Field *fields_on(Pdf *p, int page, int *n)
{
	Obj *a = annots(p, page);
	const PdfPage *g = pdf_page(p, page);
	Field *l = NULL;
	*n = 0;
	for (int i = 0; a->t == P_ARR && i < a->n && i < 20000; i++) {
		Obj *o = pdf_is(p, &a->v[i]);
		double r[4];
		if (a->v[i].t != P_REF || o->t != P_DICT || !pdf_name_is(pdf_at(p, o, "Subtype"), "Widget") || !pdf_rect(p, pdf_at(p, o, "Rect"), r) || (pdf_int(pdf_at(p, o, "F"), 0) & 2))
			continue;
		int num = a->v[i].ref.num, where = 0;
		Obj *ft = inherited(p, o, "FT", &where), *v = inherited(p, o, "V", NULL);
		int ff = pdf_int(inherited(p, o, "Ff", NULL), 0);
		l = grown(l, (size_t)(*n + 1) * sizeof *l);
		Field *f = &l[(*n)++];
		*f = (Field){.num = num, .page = page, .at = seen(g, r), .fixed = (ff & 1) != 0};
		f->kind = pdf_name_is(ft, "Tx") ? F_TEXT : pdf_name_is(ft, "Ch") ? F_CHOICE : pdf_name_is(ft, "Sig") ? F_SIGN : ff & 1 << 16 ? F_BUTTON : ff & 1 << 15 ? F_RADIO : F_CHECK;
		/* (the field: the one with a name, where a box has none of its own) */
		Obj *q = o;
		f->field = num;
		for (int k = 0; k < 20 && pdf_at(p, q, "T")->t != P_STR; k++) {
			Obj *up = pdf_raw(p, q, "Parent");
			if (!up || up->t != P_REF)
				break;
			f->field = up->ref.num, q = pdf_is(p, up);
		}
		f->name = joined(p, o), f->value = pdf_text(v->t == P_ARR ? pdf_nth(p, v, 0) : v);
		if (f->kind == F_CHECK || f->kind == F_RADIO) {
			Obj *ap = pdf_at(p, pdf_at(p, o, "AP"), "N"), *as = pdf_at(p, o, "AS");
			for (int k = 0; ap->t == P_DICT && k < ap->n && !f->on; k++)
				if (strcmp(ap->v[2 * k].s, "Off"))
					f->on = strdup(ap->v[2 * k].s);
			if (!f->on)
				f->on = strdup("Yes");
			f->ticked = as->t == P_NAME ? !strcmp(as->s, f->on) : v->t == P_NAME && !strcmp(v->s, f->on);
		}
		if (f->kind == F_TEXT)
			f->lines = (ff & 1 << 12) != 0, f->password = (ff & 1 << 13) != 0, f->comb = (ff & 1 << 24) != 0, f->most = pdf_int(inherited(p, o, "MaxLen", NULL), 0);
		if (f->kind == F_CHOICE) {
			Obj *op_ = inherited(p, o, "Opt", NULL);
			f->multi = (ff & 1 << 21) != 0, f->typed = (ff & 1 << 18) != 0;
			for (int k = 0; op_->t == P_ARR && k < op_->n && k < 5000; k++) {
				Obj *e = pdf_nth(p, op_, k);
				f->option = grown(f->option, (size_t)(k + 1) * sizeof *f->option), f->means = grown(f->means, (size_t)(k + 1) * sizeof *f->means);
				f->option[k] = pdf_text(e->t == P_ARR ? pdf_nth(p, e, 1) : e), f->means[k] = pdf_text(e->t == P_ARR ? pdf_nth(p, e, 0) : e), f->noptions = k + 1;
			}
		}
		uint32_t c = 0;
		Obj *da = inherited(p, o, "DA", NULL);
		if (da->t != P_STR)
			da = pdf_at(p, pdf_at(p, pdf_root(p), "AcroForm"), "DA");
		if (da->t == P_STR)
			appearance(da->s, &f->size, &c);
	}
	return l;
}
void fields_free(Field *l, int n)
{
	for (int i = 0; i < n; i++) {
		for (int k = 0; k < l[i].noptions; k++)
			free(l[i].option[k]), free(l[i].means[k]);
		free(l[i].option), free(l[i].means), free(l[i].name), free(l[i].value), free(l[i].on);
	}
	free(l);
}

static void tick_draw(Paper *pp, void *arg)
{
	const Words *q = arg;
	words_draw(pp, arg);
	if (q->comb == -1) {
		double w = q->w, h = q->h, s[6] = {w * 0.2, h * 0.52, w * 0.42, h * 0.76, w * 0.8, h * 0.24};
		paper_lines(pp, s, 3, 0, fmax(fmin(w, h) * 0.13, 0.8), rgb(q->color));
	}
}

static void box_shown(Pdf *p, int num, const char *shown, int kind)   /* (a box as it looks with that in it) */
{
	Obj *o = pdf_touch(p, num), *mk = pdf_at(p, o, "MK"), *da = inherited(p, o, "DA", NULL), *bg = pdf_at(p, mk, "BG"), *bc = pdf_at(p, mk, "BC");
	double r[4], size = 0;
	uint32_t c = 0;
	int ff = pdf_int(inherited(p, o, "Ff", NULL), 0), turn = ((pdf_int(pdf_at(p, mk, "R"), 0) % 360) + 360) % 360;
	if (!pdf_rect(p, pdf_at(p, o, "Rect"), r))
		return;
	if (da->t != P_STR)
		da = pdf_at(p, pdf_at(p, pdf_root(p), "AcroForm"), "DA");
	if (da->t == P_STR)
		appearance(da->s, &size, &c);
	PdfPage g = {0, {0, 0, 0, 0}, turn};
	double w = turn % 180 ? r[3] - r[1] : r[2] - r[0], h = turn % 180 ? r[2] - r[0] : r[3] - r[1];
	w = fmax(w, 1), h = fmax(h, 1);
	Words q = {.text = shown, .w = w, .h = h, .color = c, .align = pdf_int(inherited(p, o, "Q", NULL), 0)};
	q.one = !(kind == F_TEXT && ff & 1 << 12);
	q.comb = kind == F_TEXT && ff & 1 << 24 ? pdf_int(inherited(p, o, "MaxLen", NULL), 0) : 0;
	if (bg->t == P_ARR && bg->n)
		q.back = "", q.fill = color_from(p, bg, 0xffffff);
	if (bc->t == P_ARR && bc->n)
		q.border = "", q.line = color_from(p, bc, 0), q.line_w = pdf_num(pdf_at(p, pdf_at(p, o, "BS"), "W"), 1);
	if (size <= 0) {   /* (as big as fits) */
		size = q.one ? fmin(h * 0.72, 12) : 12;
		q.size = size;
		while (q.size > 4 && (q.one ? face_width(face_of(FACE, 0, 0), q.size, shown, (int)strlen(shown)) > w - 4 : words_on(NULL, &q) > h))
			q.size -= 0.5;
	} else
		q.size = size;
	int f = form_papered(p, w, h, words_draw, &q);
	if (f) {
		turned_form(p, f, &g, w, h);
		shows(p, o, f);
	}
}

static void each_box(Pdf *p, int num, void (*fn)(Pdf *, int, void *), void *arg, int deep)
{
	Obj *k = pdf_at(p, pdf_obj(p, num), "Kids");
	if (pdf_name_is(pdf_at(p, pdf_obj(p, num), "Subtype"), "Widget"))
		fn(p, num, arg);
	for (int i = 0; k->t == P_ARR && i < k->n && deep < 10; i++)
		if (k->v[i].t == P_REF)
			each_box(p, k->v[i].ref.num, fn, arg, deep + 1);
}

typedef struct { const Field *f; const char *value, *shown; } Setting;
static void box_set(Pdf *p, int num, void *arg)
{
	const Setting *s = arg;
	if (s->f->kind == F_TEXT || s->f->kind == F_CHOICE) {
		box_shown(p, num, s->shown, s->f->kind);
		return;
	}
	Obj *o = pdf_touch(p, num), *ap = pdf_at(p, pdf_at(p, o, "AP"), "N");
	int is = 0;
	if (*s->value) {
		if (ap->t == P_DICT)
			is = pdf_raw(p, ap, s->value) != NULL;
		else
			is = num == s->f->num;
		if (s->f->kind == F_RADIO && num != s->f->num)   /* (only one, though others have the same name for theirs) */
			is = is && !(s->f->field == s->f->num) && (pdf_int(inherited(p, o, "Ff", NULL), 0) & 1 << 25);
	}
	if (ap->t != P_DICT) {   /* (it had no looks: a tick, and none) */
		double r[4] = {0, 0, 12, 12};
		pdf_rect(p, pdf_at(p, o, "Rect"), r);
		Words q = {.text = "", .size = 8, .w = fmax(r[2] - r[0], 1), .h = fmax(r[3] - r[1], 1), .one = 1, .comb = -1, .border = "", .line_w = 1};
		Obj n = pdf_mdict(), a = pdf_mdict();
		pdf_set(p, &n, s->f->on, pdf_mref(form_papered(p, q.w, q.h, tick_draw, &q)));
		q.comb = 0;
		pdf_set(p, &n, "Off", pdf_mref(form_papered(p, q.w, q.h, tick_draw, &q)));
		pdf_set(p, &a, "N", n), pdf_set(p, pdf_touch(p, num), "AP", a);
	}
	pdf_set(p, pdf_touch(p, num), "AS", pdf_mname(p, is ? s->value : "Off"));
}

int field_set(Pdf *p, const Field *f, const char *value)
{
	Setting s = {f, value, value};
	Obj *o = pdf_touch(p, f->field), v = {0};
	if (f->kind == F_CHECK || f->kind == F_RADIO)
		v = pdf_mname(p, *value ? value : "Off");
	else if (f->kind == F_TEXT || f->kind == F_CHOICE) {
		v = pdf_mtext(p, value);
		for (int i = 0; f->kind == F_CHOICE && i < f->noptions; i++)
			if (!strcmp(f->means[i], value)) {
				s.shown = f->option[i];
				Obj ix = pdf_marr();
				pdf_push(p, &ix, pdf_mint(i)), pdf_set(p, o, "I", ix);
			}
	} else
		return 0;
	pdf_set(p, o, "V", v), pdf_unset(o, "RV");
	char *stars = NULL;
	if (f->password) {
		stars = grown(NULL, strlen(value) + 1), memset(stars, '*', strlen(value)), stars[strlen(value)] = 0;
		s.shown = stars;
	}
	each_box(p, f->field, box_set, &s, 0);
	free(stars);
	Obj *form = pdf_raw(p, pdf_root(p), "AcroForm");
	if (form) {   /* (its looks are made: nobody need make them again. An XFA form would show its own values instead) */
		Obj *t = pdf_is(p, form);
		if (pdf_raw(p, t, "XFA") || pdf_raw(p, t, "NeedAppearances")) {
			Obj *root = pdf_raw(p, pdf_trailer(p), "Root");
			if (form->t == P_REF)
				pdf_touch(p, form->ref.num);
			else if (root && root->t == P_REF)
				pdf_touch(p, root->ref.num);
			pdf_unset(t, "XFA"), pdf_unset(t, "NeedAppearances");
		}
	}
	return pdf_commit(p, _("Form"));
}

/* ---------- where links and contents go ---------- */

static Obj *named(Pdf *p, Obj *node, const Obj *name, int deep)
{
	Obj *n = pdf_at(p, node, "Names"), *k = pdf_at(p, node, "Kids");
	for (int i = 0; n->t == P_ARR && i + 1 < n->n; i += 2) {
		Obj *s = pdf_nth(p, n, i);
		if (s->t == P_STR && s->n == name->n && !memcmp(s->s, name->s, (size_t)s->n))
			return pdf_nth(p, n, i + 1);
	}
	for (int i = 0; k->t == P_ARR && i < k->n && deep < 20; i++) {
		Obj *q = pdf_nth(p, k, i), *lim = pdf_at(p, q, "Limits"), *a = pdf_nth(p, lim, 0), *b = pdf_nth(p, lim, 1);
		if (a->t == P_STR && b->t == P_STR) {
			int m = a->n < name->n ? a->n : name->n, c = memcmp(name->s, a->s, (size_t)m);
			if (c < 0 || (!c && name->n < a->n))
				continue;
			m = b->n < name->n ? b->n : name->n, c = memcmp(name->s, b->s, (size_t)m);
			if (c > 0 || (!c && name->n > b->n))
				continue;
		}
		Obj *r = named(p, q, name, deep + 1);
		if (r->t != P_NULL)
			return r;
	}
	return pdf_is(p, NULL);
}

static void place(Pdf *p, Obj *d, int *page, double *y)
{
	*page = -1, *y = 0;
	if (d->t == P_NAME)
		d = pdf_at(p, pdf_at(p, pdf_root(p), "Dests"), d->s);
	else if (d->t == P_STR) {
		Obj *r = named(p, pdf_at(p, pdf_at(p, pdf_root(p), "Names"), "Dests"), d, 0);
		d = r->t != P_NULL ? r : pdf_at(p, pdf_at(p, pdf_root(p), "Dests"), d->s);
	}
	if (d->t == P_DICT)
		d = pdf_at(p, d, "D");
	if (d->t != P_ARR || !d->n)
		return;
	*page = d->v[0].t == P_REF ? pdf_page_of(p, d->v[0].ref.num) : pdf_int(&d->v[0], -1);
	if (*page < 0 || *page >= pdf_pages(p)) {
		*page = -1;
		return;
	}
	Obj *how = pdf_nth(p, d, 1), *t = pdf_nth(p, d, pdf_name_is(how, "XYZ") ? 3 : pdf_name_is(how, "FitH") || pdf_name_is(how, "FitBH") ? 2 : pdf_name_is(how, "FitR") ? 5 : 99);
	if (t->t == P_INT || t->t == P_REAL) {
		double x, w, h;
		const PdfPage *g = pdf_page(p, *page);
		pdf_from_page(g, g->box[0], pdf_num(t, 0), &x, y), pdf_page_size(g, &w, &h);
		*y = fmin(fmax(*y, 0), h);
	}
}

static void goes(Pdf *p, Obj *o, int *page, double *y, char **uri)
{
	Obj *a = pdf_at(p, o, "A"), *d = pdf_at(p, o, "Dest"), *s = pdf_at(p, a, "S");
	*uri = NULL, *page = -1, *y = 0;
	if (d->t != P_NULL)
		place(p, d, page, y);
	else if (pdf_name_is(s, "GoTo"))
		place(p, pdf_at(p, a, "D"), page, y);
	else if (pdf_name_is(s, "URI"))
		*uri = pdf_text(pdf_at(p, a, "URI"));
	else if (pdf_name_is(s, "Named")) {
		Obj *n = pdf_at(p, a, "N");
		*page = pdf_name_is(n, "FirstPage") ? 0 : pdf_name_is(n, "LastPage") ? pdf_pages(p) - 1 : -1;
	}
}

Link *links_on(Pdf *p, int page, int *n)
{
	Obj *a = annots(p, page);
	const PdfPage *g = pdf_page(p, page);
	Link *l = NULL;
	*n = 0;
	for (int i = 0; a->t == P_ARR && i < a->n && i < 50000; i++) {
		Obj *o = pdf_nth(p, a, i);
		double r[4];
		if (!pdf_name_is(pdf_at(p, o, "Subtype"), "Link") || !pdf_rect(p, pdf_at(p, o, "Rect"), r))
			continue;
		Link k = {.at = seen(g, r)};
		goes(p, o, &k.page, &k.y, &k.uri);
		if (k.page < 0 && !k.uri)
			continue;
		l = grown(l, (size_t)(*n + 1) * sizeof *l), l[(*n)++] = k;
	}
	return l;
}
void links_free(Link *l, int n)
{
	for (int i = 0; i < n; i++)
		free(l[i].uri);
	free(l);
}

static void contents_in(Pdf *p, Obj *raw, int level, Entry_ **l, int *n)
{
	for (; raw && raw->t == P_REF && *n < 20000 && level < 20;) {
		Obj *o = pdf_is(p, raw);
		if (o->t != P_DICT)
			break;
		*l = grown(*l, (size_t)(*n + 1) * sizeof **l);
		Entry_ *e = &(*l)[(*n)++];
		*e = (Entry_){.title = pdf_text(pdf_at(p, o, "Title")), .level = level};
		for (char *c = e->title; *c; c++)
			*c = *c == '\n' || *c == '\r' || *c == '\t' ? ' ' : *c;
		goes(p, o, &e->page, &e->y, &e->uri);
		Obj *kid = pdf_raw(p, o, "First"), *next = pdf_raw(p, o, "Next");
		if (kid)
			contents_in(p, kid, level + 1, l, n);
		if (next && next->t == P_REF && next->ref.num == raw->ref.num)
			break;
		raw = next;
	}
}
Entry_ *contents_of(Pdf *p, int *n)
{
	Entry_ *l = NULL;
	*n = 0;
	contents_in(p, pdf_raw(p, pdf_at(p, pdf_root(p), "Outlines"), "First"), 0, &l, n);
	return l;
}
void contents_free(Entry_ *l, int n)
{
	for (int i = 0; i < n; i++)
		free(l[i].title), free(l[i].uri);
	free(l);
}
char *info_of(Pdf *p, const char *key) { return pdf_text(pdf_at(p, pdf_at(p, pdf_trailer(p), "Info"), key)); }

/* ---------- pages ---------- */

static Obj *above(Pdf *p, Obj *g, const char *key)   /* (what a page has, or the tree over it says for it) */
{
	for (int i = 0; i < 60 && g->t == P_DICT; i++, g = pdf_at(p, g, "Parent")) {
		Obj *v = pdf_raw(p, g, key);
		if (v)
			return v;
	}
	return NULL;
}

static int tree(Pdf *p)   /* (every page straight under the one root, with all it needs: the root's number) */
{
	Obj *r = pdf_raw(p, pdf_root(p), "Pages");
	if (!r || r->t != P_REF)
		return 0;
	int root = r->ref.num;
	Obj *t = pdf_touch(p, root);
	static const char *const keys[] = {"Resources", "MediaBox", "CropBox", "Rotate"};
	for (int i = 0; i < pdf_pages(p); i++) {
		int num = pdf_page(p, i)->num;
		Obj *g = pdf_obj(p, num), *up = pdf_raw(p, g, "Parent");
		for (int k = 0; k < 4; k++)
			if (!pdf_raw(p, g, keys[k])) {
				Obj *v = above(p, g, keys[k]);
				if (v) {
					Obj c = pdf_copy(p, v);
					pdf_set(p, pdf_touch(p, num), keys[k], c);
				}
			}
		if (!up || up->t != P_REF || up->ref.num != root)
			pdf_set(p, pdf_touch(p, num), "Parent", pdf_mref(root));
	}
	for (int k = 0; k < 4; k++)
		pdf_unset(t, keys[k]);
	return root;
}

static void kids(Pdf *p, int root, const int *num, int n)
{
	Obj k = pdf_marr(), *t = pdf_touch(p, root);
	for (int i = 0; i < n; i++)
		pdf_push(p, &k, pdf_mref(num[i]));
	pdf_set(p, t, "Kids", k), pdf_set(p, t, "Count", pdf_mint(n));
	pdf_pages_changed(p);
}

int pages_turn(Pdf *p, const int *which, int n, int by)
{
	for (int i = 0; i < n; i++) {
		const PdfPage *g = pdf_page(p, which[i]);
		pdf_set(p, pdf_touch(p, g->num), "Rotate", pdf_mint(((g->turn + by) % 360 + 360) % 360));
	}
	return pdf_commit(p, _("Rotate"));
}

int pages_order(Pdf *p, const int *order, int n, const char *what)
{
	int root = n > 0 ? tree(p) : 0, *num = grown(NULL, (size_t)n * sizeof *num);
	for (int i = 0; i < n; i++)
		num[i] = pdf_page(p, order[i])->num;
	if (root)
		kids(p, root, num, n);
	free(num);
	return root && pdf_commit(p, what);
}

static void put_in(Pdf *p, int root, int at, const int *add, int n)
{
	int had = pdf_pages(p), *num = grown(NULL, (size_t)(had + n) * sizeof *num);
	for (int i = 0; i < had; i++)
		num[i < at ? i : i + n] = pdf_page(p, i)->num;
	memcpy(num + at, add, (size_t)n * sizeof *num);
	kids(p, root, num, had + n);
	free(num);
}

static void take_in(Pdf *p, Pdf *from, const int *which, int n, int *made)
{
	(void)pdf_import(p, from, 0);
	for (int i = 0; i < n; i++)   /* (their numbers first: links from one to another go on working) */
		made[i] = pdf_new(p, (Obj){0}), pdf_import_as(p, pdf_page(from, which[i])->num, made[i]);
	int root = tree(p);
	static const char *const keys[] = {"Resources", "MediaBox", "CropBox", "Rotate"};
	Obj fields = pdf_marr();
	for (int i = 0; i < n; i++) {
		Obj *g = pdf_obj(from, pdf_page(from, which[i])->num), d = pdf_mdict();
		for (int k = 0; k < 4; k++) {
			Obj *v = above(from, g, keys[k]);
			if (v)
				pdf_set(p, &d, keys[k], pdf_bring(p, from, v));
		}
		for (int k = 0; k < g->n; k++)
			if (strcmp(g->v[2 * k].s, "Parent") && strcmp(g->v[2 * k].s, "StructParents") && strcmp(g->v[2 * k].s, "B") && !pdf_raw(p, &d, g->v[2 * k].s))
				pdf_set(p, &d, g->v[2 * k].s, pdf_bring(p, from, &g->v[2 * k + 1]));
		pdf_set(p, &d, "Parent", pdf_mref(root));
		*pdf_touch(p, made[i]) = d;
		/* (a form's boxes: the fields they're of belong to the form) */
		Obj *a = pdf_at(p, pdf_obj(p, made[i]), "Annots");
		for (int k = 0; a->t == P_ARR && k < a->n; k++) {
			if (a->v[k].t != P_REF || !pdf_name_is(pdf_at(p, &a->v[k], "Subtype"), "Widget"))
				continue;
			int num = a->v[k].ref.num, there = 0;
			for (int j = 0; j < 20; j++) {
				Obj *up = pdf_raw(p, pdf_obj(p, num), "Parent");
				if (!up || up->t != P_REF)
					break;
				num = up->ref.num;
			}
			for (int j = 0; j < fields.n; j++)
				there |= fields.v[j].ref.num == num;
			if (!there)
				pdf_push(p, &fields, pdf_mref(num));
		}
	}
	if (fields.n) {
		Obj *r = pdf_raw(p, pdf_trailer(p), "Root"), *f = pdf_raw(p, pdf_root(p), "AcroForm"), *src = pdf_at(from, pdf_root(from), "AcroForm");
		if (!f && r && r->t == P_REF) {
			Obj d = pdf_mdict();
			static const char *const has[] = {"DR", "DA", "Q"};
			for (int i = 0; i < 3; i++) {
				Obj *v = pdf_raw(from, src, has[i]);
				if (v)
					pdf_set(p, &d, has[i], pdf_bring(p, from, v));
			}
			pdf_set(p, &d, "Fields", fields);
			pdf_set(p, pdf_touch(p, r->ref.num), "AcroForm", pdf_mref(pdf_new(p, d)));
		} else if (f) {
			Obj *t = f->t == P_REF ? pdf_touch(p, f->ref.num) : pdf_is(p, f), *l = pdf_raw(p, t, "Fields");
			if (r && r->t == P_REF)
				pdf_touch(p, r->ref.num);
			if (l && l->t == P_REF)
				l = pdf_touch(p, l->ref.num);
			for (int i = 0; l && i < fields.n; i++)
				pdf_push(p, l, fields.v[i]);
			if (!l)
				pdf_set(p, t, "Fields", fields);
		}
	}
	pdf_import_done(p);
}

int pages_insert(Pdf *p, int at, Pdf *from, const int *which, int n)
{
	int *made = grown(NULL, (size_t)n * sizeof *made), root;
	take_in(p, from, which, n, made);
	root = tree(p);
	if (root)
		put_in(p, root, at, made, n);
	free(made);
	return root && pdf_commit(p, _("Insert Pages"));
}

int pages_blank(Pdf *p, int at, double w, double h)
{
	int root = tree(p);
	Obj g = pdf_mdict();
	pdf_set(p, &g, "Type", pdf_mname(p, "Page")), pdf_set(p, &g, "Parent", pdf_mref(root)), pdf_set(p, &g, "MediaBox", rect_obj(p, 0, 0, w, h)), pdf_set(p, &g, "Resources", pdf_mdict());
	int num = pdf_new(p, g);
	if (root)
		put_in(p, root, at, &num, 1);
	return root && pdf_commit(p, _("Insert Pages"));
}

int pages_picture(Pdf *p, int at, const uint32_t *argb, int w, int h, double pw, double ph)
{
	double k = fmin(pw / w, ph / h);
	Shown q = {argb, w, h, pw, ph, (pw - w * k) / 2, (ph - h * k) / 2, w * k, h * k};
	Pdf *f = papered(pw, ph, picture_draw, &q);
	int one = 0, r = f && pages_insert(p, at, f, &one, 1);
	pdf_free(f);
	return r;
}

uint8_t *pages_extract(Pdf *p, const int *which, int n, size_t *size)
{
	Pdf *q = pdf_blank();
	uint8_t *d = NULL;
	Obj *info = pdf_raw(p, pdf_trailer(p), "Info");
	(void)pdf_import(q, p, 0);
	if (info && info->t == P_REF) {
		Obj v = pdf_bring(q, p, info);
		pdf_set(q, pdf_trailer(q), "Info", v);
	}
	int *made = grown(NULL, (size_t)n * sizeof *made), root = tree(q);
	take_in(q, p, which, n, made);
	put_in(q, root, 0, made, n);
	free(made);
	d = pdf_whole(q, size);
	pdf_free(q);
	return d;
}
