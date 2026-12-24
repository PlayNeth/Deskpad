/* Pages on the screen and in a PDF (see paper.h). The PDF is written by us: its text with the fonts' own glyphs, only
 * those used of each (HarfBuzz's subsetter), and what they say, so it can be searched and copied. */
#include "paper.h"
#include "tools.h"
#include "util.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb-ot.h>
#include <hb-subset.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>

/* ---------- letters ---------- */

struct Face { char family[64]; int bold, italic; BFont *f; long used; };

Face *face_of(const char *family, int bold, int italic)
{
	static Face kept[64];
	static int n;
	static long now;
	int i = 0;
	bold = bold != 0, italic = italic != 0;
	while (i < n && (kept[i].bold != bold || kept[i].italic != italic || strcmp(kept[i].family, family)))
		i++;
	if (i == n) {
		if (n == 64) {
			i = 0;
			for (int k = 1; k < n; k++)
				i = kept[k].used < kept[i].used ? k : i;
			font_close(kept[i].f);
		} else
			n++;
		char p[256];
		works_pattern(p, sizeof p, family, bold, italic);
		setf(kept[i].family, sizeof kept[i].family, "%s", family);
		kept[i].bold = bold, kept[i].italic = italic, kept[i].f = font_open_exact(ui_display(), p);
	}
	kept[i].used = ++now;
	return &kept[i];
}

double face_width(Face *f, double size, const char *s, int len) { return f->f ? font_width(f->f, s, len) * size / FONT_EM : 0; }
double face_ascent(Face *f, double size) { return f->f ? font_ascent(f->f) * size / FONT_EM : size; }
double face_height(Face *f, double size) { return f->f ? font_height(f->f) * size / FONT_EM : size; }
double face_line(Face *f, double size) { return f->f ? font_line_height(f->f) * size / FONT_EM : size; }
int face_fit(Face *f, double size, const char *s, int len, double w)
{
	return f->f ? font_line(f->f, s, len, (int)(w * FONT_EM / size + 0.5)) : len;
}

/* ---------- a PDF's parts ---------- */

typedef struct { char *p; size_t n, cap; } Buf;

static void put(Buf *b, const void *d, size_t n)
{
	if (b->n + n + 1 > b->cap) {
		b->cap = (b->n + n + 1) * 2;
		if (!(b->p = realloc(b->p, b->cap)))
			abort();
	}
	memcpy(b->p + b->n, d, n), b->n += n, b->p[b->n] = 0;
}

static void putf(Buf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void putf(Buf *b, const char *fmt, ...)
{
	char t[1024];
	va_list a;
	va_start(a, fmt);
	int n = vsnprintf(t, sizeof t, fmt, a);
	va_end(a);
	put(b, t, n < 0 ? 0 : (size_t)n < sizeof t ? (size_t)n : sizeof t - 1);
}

static void num(Buf *b, double v)   /* (a point on the page, to a thousandth; a dot whatever the country) */
{
	char t[32];
	long k = lround(fmin(fmax(v, -1e12), 1e12) * 1000);   /* (a damaged file's can be anywhere) */
	int n = snprintf(t, sizeof t, "%s%ld", k < 0 ? "-" : "", labs(k) / 1000), f = (int)(labs(k) % 1000);
	if (f) {
		n += snprintf(t + n, sizeof t - (size_t)n, ".%03d", f);
		while (t[n - 1] == '0')
			n--;
	}
	t[n++] = ' ';
	put(b, t, (size_t)n);
}

typedef struct {   /* a font used: the glyphs of it that are, and what each stands for */
	char *file;
	int index;
	unsigned char *used;      /* (a bit each, 65536 of them) */
	uint32_t *says;           /* (a glyph's characters: their place in `words` + 1) */
	float *adv;
	int obj;
} PdfFont;
typedef struct { uint64_t sum; int w, h, obj; } PdfImage;

struct Paper {
	/* the screen's */
	Surface *s;
	double ox, oy, k;
	/* the PDF's */
	FILE *out;
	char *path;
	long *at;                 /* (where each object is) */
	int nobj, cobj, bad;
	Buf page, links;          /* (what the page draws, being made) */
	double pw, ph;
	int *pages, npage, cpage, started, clipped;
	PdfFont *font;
	int nfont;
	PdfImage *img;
	int nimg;
	Buf words;                /* (what glyphs say, each with its end) */
	char title[256], program[64];
	char set[64];             /* (the colour and width set now) */
	RGB fillc, linec;
	double width;
	int dash;
	double alpha;
	int alphas[101], nalpha;  /* (how see-through what's in the PDF is, in hundredths: each has a name there) */
	struct Space { double ox, oy, k, turn, w, h, mx, my, mk, alpha; Surface *s; int W, H, pad, clipped; } space[16];
	int nspace, off;          /* (off: drawn into a picture of its own now, to be turned) */
	double mx, my, mk;        /* (a PDF's: where a space is on its page, for the links) */
};

static int object(Paper *p)
{
	if (p->nobj + 1 >= p->cobj && !(p->at = realloc(p->at, (size_t)(p->cobj = p->cobj ? p->cobj * 2 : 64) * sizeof *p->at)))
		abort();
	p->at[++p->nobj] = 0;
	return p->nobj;
}

static void begin(Paper *p, int obj)
{
	p->at[obj] = ftell(p->out);
	fprintf(p->out, "%d 0 obj\n", obj);
}

static void stream(Paper *p, int obj, const char *dict, const void *data, size_t n)
{
	uLongf z = compressBound(n);
	Bytef *o = malloc(z);
	if (!o || compress2(o, &z, data, n, 6) != Z_OK) {
		p->bad = 1;
		free(o);
		return;
	}
	begin(p, obj);
	fprintf(p->out, "<<%s/Filter/FlateDecode/Length %lu>>\nstream\n", dict, (unsigned long)z);
	fwrite(o, 1, z, p->out);
	fputs("\nendstream\nendobj\n", p->out);
	free(o);
}

static void text_string(FILE *f, const char *s)   /* (a title: UTF-16, in hexadecimal) */
{
	fputs("<FEFF", f);
	for (const unsigned char *u = (const unsigned char *)s; *u;) {
		unsigned c = *u++, n = c < 0x80 ? 0 : c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
		c = n == 3 ? c & 7 : n == 2 ? c & 15 : n == 1 ? c & 31 : c;
		while (n-- && (*u & 0xc0) == 0x80)
			c = c << 6 | (*u++ & 0x3f);
		if (c > 0xffff)
			fprintf(f, "%04X%04X", 0xd800 + ((c - 0x10000) >> 10), 0xdc00 + ((c - 0x10000) & 0x3ff));
		else
			fprintf(f, "%04X", c);
	}
	fputc('>', f);
}

Paper *paper_pdf(const char *path, const char *title, const char *program)
{
	FILE *f = fopen(path, "wb");
	if (!f)
		return NULL;
	Paper *p = calloc(1, sizeof *p);
	if (!p)
		abort();
	p->out = f, p->path = strdup(path), p->k = p->mk = p->alpha = 1;
	setf(p->title, sizeof p->title, "%s", title), setf(p->program, sizeof p->program, "%s", program);
	fputs("%PDF-1.6\n%\xe2\xe3\xcf\xd3\n", f);
	object(p), object(p), object(p);   /* (1 the catalog, 2 the list of pages, 3 what they use) */
	return p;
}

Paper *paper_screen(Surface *s, double x, double y, double scale)
{
	Paper *p = calloc(1, sizeof *p);
	if (!p)
		abort();
	p->s = s, p->ox = x, p->oy = y, p->k = scale, p->alpha = 1;
	return p;
}

int paper_on_screen(const Paper *p) { return p->s != NULL; }
double paper_scale(const Paper *p) { return p->k; }

static void page_end(Paper *p)
{
	if (!p->started)
		return;
	paper_unclip(p);
	int body = object(p), page = object(p);
	stream(p, body, "", p->page.p ? p->page.p : "", p->page.n);
	begin(p, page);
	Buf b = {0};
	num(&b, p->pw), num(&b, p->ph);
	fprintf(p->out, "<</Type/Page/Parent 2 0 R/MediaBox[0 0 %s]/Resources 3 0 R/Contents %d 0 R", b.p, body);
	if (p->links.n)
		fprintf(p->out, "/Annots[%s]", p->links.p);
	fputs(">>\nendobj\n", p->out);
	free(b.p);
	if (p->npage == p->cpage && !(p->pages = realloc(p->pages, (size_t)(p->cpage = p->cpage ? p->cpage * 2 : 32) * sizeof *p->pages)))
		abort();
	p->pages[p->npage++] = page;
	p->page.n = p->links.n = 0, p->started = 0;
}

void paper_page(Paper *p, double w, double h)
{
	if (p->s)
		return;
	page_end(p);
	p->pw = w, p->ph = h, p->started = 1;
	p->fillc = p->linec = (RGB){0, 0, 0}, p->width = 1, p->dash = LINE_SOLID, p->alpha = 1, p->nspace = 0, p->mx = p->my = 0, p->mk = 1;
	putf(&p->page, "1 J 1 j\n");
}

void paper_free(Paper *p)
{
	if (!p)
		return;
	for (int i = 0; i < p->nfont; i++)
		free(p->font[i].file), free(p->font[i].used), free(p->font[i].says), free(p->font[i].adv);
	free(p->font), free(p->img), free(p->at), free(p->pages), free(p->page.p), free(p->links.p), free(p->words.p), free(p->path), free(p);
}

/* ---------- shapes ---------- */

static int px_(double v) { return (int)floor(v + 0.5); }
static int sx(const Paper *p, double x) { return px_(p->ox + x * p->k); }
static int sy(const Paper *p, double y) { return px_(p->oy + y * p->k); }

static void block(Paper *p, int x, int y, int w, int h, RGB c)   /* (a rectangle on the screen) */
{
	if (!p->off && p->alpha >= 1) {
		fill(p->s->pm, x, y, w, h, c);
		return;
	}
	unsigned a = (unsigned)(p->alpha * 65535);   /* (a picture's own see-through part needs it said) */
	XRenderColor k = {(unsigned short)(c.r * 257u * a / 65535), (unsigned short)(c.g * 257u * a / 65535), (unsigned short)(c.b * 257u * a / 65535), (unsigned short)a};
	dfillrender(p->s->pic, PictOpOver, &k, x, y, w, h);
}

static void ink(Paper *p, RGB c, int line)
{
	RGB *was = line ? &p->linec : &p->fillc;
	if (was->r == c.r && was->g == c.g && was->b == c.b)
		return;
	*was = c;
	num(&p->page, c.r / 255.0), num(&p->page, c.g / 255.0), num(&p->page, c.b / 255.0);
	putf(&p->page, line ? "RG\n" : "rg\n");
}

static void pen(Paper *p, double width, int kind, RGB c)
{
	ink(p, c, 1);
	if (fabs(p->width - width) > 1e-4) {
		num(&p->page, width), putf(&p->page, "w\n");
		p->dash = kind != LINE_SOLID ? -1 : p->dash;   /* (its dashes go by its width) */
	}
	p->width = width;
	if (kind == p->dash)
		return;
	p->dash = kind;
	if (kind == LINE_SOLID)
		putf(&p->page, "[] 0 d 1 J\n");
	else {
		putf(&p->page, "[");
		num(&p->page, kind == LINE_DASHED ? width * 4 : width), num(&p->page, kind == LINE_DASHED ? width * 2 : width);
		putf(&p->page, "] 0 d 0 J\n");
	}
}

void paper_fill(Paper *p, double x, double y, double w, double h, RGB c)
{
	if (p->s) {   /* (never so thin that it's gone) */
		int x0 = sx(p, x), y0 = sy(p, y), x1 = sx(p, x + w), y1 = sy(p, y + h);
		block(p, x0, y0, x1 > x0 ? x1 - x0 : 1, y1 > y0 ? y1 - y0 : 1, c);
		return;
	}
	ink(p, c, 0);
	num(&p->page, x), num(&p->page, p->ph - y - h), num(&p->page, w), num(&p->page, h), putf(&p->page, "re f\n");
}

static void smooth(Paper *p, const double *xy, int n, RGB c)   /* (a shape on the screen, its edges smooth) */
{
	XPointDouble small[256], *q = n <= 256 ? small : malloc((size_t)n * sizeof *q);
	if (!q)
		return;
	for (int i = 0; i < n; i++) {   /* (the screen's own pixels) */
		q[i].x = draw_ox + (p->ox + xy[2 * i] * p->k) * draw_pct / 100;
		q[i].y = draw_oy + (p->oy + xy[2 * i + 1] * p->k) * draw_pct / 100;
	}
	Picture ink = None;
	if (p->alpha < 1) {
		unsigned a = (unsigned)(p->alpha * 65535);
		XRenderColor k = {(unsigned short)(c.r * 257u * a / 65535), (unsigned short)(c.g * 257u * a / 65535), (unsigned short)(c.b * 257u * a / 65535), (unsigned short)a};
		ink = XRenderCreateSolidFill(ui_display(), &k);
	}
	XRenderCompositeDoublePoly(ui_display(), PictOpOver, ink ? ink : solid_picture(c), p->s->pic, XRenderFindStandardFormat(ui_display(), PictStandardA8), 0, 0, 0, 0, q, n, WindingRule);
	if (ink)
		XRenderFreePicture(ui_display(), ink);
	if (q != small)
		free(q);
}

void paper_poly(Paper *p, const double *xy, int n, RGB c)
{
	if (n < 3)
		return;
	if (p->s) {
		smooth(p, xy, n, c);
		return;
	}
	ink(p, c, 0);
	for (int i = 0; i < n; i++)
		num(&p->page, xy[2 * i]), num(&p->page, p->ph - xy[2 * i + 1]), putf(&p->page, i ? "l " : "m ");
	putf(&p->page, "h f\n");
}

void paper_line(Paper *p, double x0, double y0, double x1, double y1, double width, int kind, RGB c)
{
	if (p->s) {
		double w = width * p->k < 1 ? 1 / p->k : width;
		if (fabs(x0 - x1) < 1e-6 || fabs(y0 - y1) < 1e-6) {   /* (on whole pixels) */
			int up = fabs(x0 - x1) < 1e-6, t = px_(w * p->k), a = up ? sy(p, fmin(y0, y1)) : sx(p, fmin(x0, x1)), z = up ? sy(p, fmax(y0, y1)) : sx(p, fmax(x0, x1));
			int at = (up ? px_(p->ox + x0 * p->k - t / 2.0) : px_(p->oy + y0 * p->k - t / 2.0)), on = kind == LINE_SOLID ? z - a : kind == LINE_DASHED ? 4 * t : t, off = kind == LINE_DASHED ? 2 * t : t;
			for (int i = a; i < z; i += on + off) {
				int l = i + on > z ? z - i : on;
				up ? block(p, at, i, t, l, c) : block(p, i, at, l, t, c);
			}
			return;
		}
		double len = hypot(x1 - x0, y1 - y0), ux = (x1 - x0) / len, uy = (y1 - y0) / len, on = kind == LINE_SOLID ? len : kind == LINE_DASHED ? 4 * w : w, off = kind == LINE_DASHED ? 2 * w : w;
		for (double i = 0; i < len; i += on + off) {
			double e = fmin(i + on, len), nx = -uy * w / 2, ny = ux * w / 2;
			const double q[] = {x0 + ux * i + nx, y0 + uy * i + ny, x0 + ux * e + nx, y0 + uy * e + ny, x0 + ux * e - nx, y0 + uy * e - ny, x0 + ux * i - nx, y0 + uy * i - ny};
			smooth(p, q, 4, c);
		}
		return;
	}
	pen(p, width, kind, c);
	num(&p->page, x0), num(&p->page, p->ph - y0), putf(&p->page, "m "), num(&p->page, x1), num(&p->page, p->ph - y1), putf(&p->page, "l S\n");
}

void paper_lines(Paper *p, const double *xy, int n, int closed, double width, RGB c)
{
	if (p->s) {
		double w = width * p->k < 1 ? 1 / p->k : width;
		for (int i = 0; i + 1 < n + (closed != 0); i++) {
			const double *a = &xy[2 * i], *b = &xy[2 * ((i + 1) % n)];
			double len = hypot(b[0] - a[0], b[1] - a[1]);
			if (len < 1e-9)
				continue;
			double nx = -(b[1] - a[1]) / len * w / 2, ny = (b[0] - a[0]) / len * w / 2;
			const double q[] = {a[0] + nx, a[1] + ny, b[0] + nx, b[1] + ny, b[0] - nx, b[1] - ny, a[0] - nx, a[1] - ny};
			smooth(p, q, 4, c);
			if (w * p->k > 1.6 && i + 2 < n + (closed != 0)) {   /* (round where they meet) */
				double o[24];
				for (int k = 0; k < 12; k++)
					o[2 * k] = b[0] + cos(k * M_PI / 6) * w / 2, o[2 * k + 1] = b[1] + sin(k * M_PI / 6) * w / 2;
				smooth(p, o, 12, c);
			}
		}
		return;
	}
	pen(p, width, LINE_SOLID, c);
	for (int i = 0; i < n; i++)
		num(&p->page, xy[2 * i]), num(&p->page, p->ph - xy[2 * i + 1]), putf(&p->page, i ? "l " : "m ");
	putf(&p->page, closed ? "s\n" : "S\n");
}

void paper_clip(Paper *p, double x, double y, double w, double h)
{
	if (p->s) {
		int x0 = sx(p, x), y0 = sy(p, y);
		draw_clip(p->s, x0, y0, sx(p, x + w) - x0, sy(p, y + h) - y0);
		return;
	}
	paper_unclip(p);
	putf(&p->page, "q "), num(&p->page, x), num(&p->page, p->ph - y - h), num(&p->page, w), num(&p->page, h), putf(&p->page, "re W n\n");
	p->clipped = 1;
}

void paper_clip_poly(Paper *p, const double *xy, int n)
{
	if (p->s)
		return;
	paper_unclip(p);
	putf(&p->page, "q ");
	for (int i = 0; i < n; i++)
		num(&p->page, xy[2 * i]), num(&p->page, p->ph - xy[2 * i + 1]), putf(&p->page, i ? "l " : "m ");
	putf(&p->page, "h W n\n");
	p->clipped = 1;
}

void paper_unclip(Paper *p)
{
	if (p->s) {
		draw_unclip(p->s);
		return;
	}
	if (p->clipped) {   /* (what was set before it is again) */
		putf(&p->page, "Q\n");
		p->fillc = p->linec = (RGB){1, 2, 3}, p->width = -1, p->dash = -1;
	}
	p->clipped = 0;
}

/* ---------- a space of its own ---------- */

void paper_alpha(Paper *p, double a)
{
	a = a < 0 ? 0 : a > 1 ? 1 : a;
	int v = (int)(a * 100 + 0.5), i = 0;
	if (p->s || v == (int)(p->alpha * 100 + 0.5)) {
		p->alpha = a;
		return;
	}
	p->alpha = a;
	while (i < p->nalpha && p->alphas[i] != v)
		i++;
	if (i == p->nalpha)
		p->alphas[p->nalpha++] = v;
	putf(&p->page, "/G%d gs\n", i + 1);
}

void paper_push(Paper *p, double x, double y, double k, double turn, double w, double h)
{
	if (p->nspace == 16)
		abort();
	struct Space *o = &p->space[p->nspace++];
	*o = (struct Space){.ox = p->ox, .oy = p->oy, .k = p->k, .turn = turn, .w = w, .h = h, .mx = p->mx, .my = p->my, .mk = p->mk, .alpha = p->alpha, .s = p->s, .clipped = p->clipped};
	if (!p->s) {
		double c = cos(turn * M_PI / 180), s = sin(turn * M_PI / 180), cx = w / 2, cy = h / 2;
		char t[160];
		p->clipped = 0;   /* (what's clipped stays so in it, as on the screen) */
		/* (six places: a thousandth would be too rough for how it's turned) */
		static const int six = 1000000;
		double m[6] = {k * c, -k * s, k * s, k * c, x + k * (cx - c * cx - s * (p->ph - cy)), p->ph - y - k * (cy - s * cx + c * (p->ph - cy))};
		int n = snprintf(t, sizeof t, "q ");
		for (int i = 0; i < 6; i++) {
			long long v = llround(fmin(fmax(m[i], -1e12), 1e12) * six);
			n += snprintf(t + n, sizeof t - (size_t)n, "%s%lld.%06lld ", v < 0 ? "-" : "", llabs(v) / six, llabs(v) % six);
		}
		putf(&p->page, "%scm\n", t);
		p->mx += x * p->mk, p->my += y * p->mk, p->mk *= k;
		return;
	}
	p->ox += x * p->k, p->oy += y * p->k, p->k *= k;
	if (fabs(turn) < 0.01 || p->off)
		return;
	/* (drawn in a picture of its own, with room round it for what goes past its edges, and that turned) */
	double pad = (w > h ? w : h) * 0.2 + 12, big = (w > h ? w : h) + 2 * pad;
	Display *d = ui_display();
	o->pad = (int)(pad * p->k);
	o->mx = p->ox, o->my = p->oy, o->mk = p->k;   /* (where it goes; how big it's drawn) */
	o->W = (int)(w * p->k) + 2 * o->pad + 2, o->H = (int)(h * p->k) + 2 * o->pad + 2;
	int W = o->W * draw_pct / 100 + 2, H = o->H * draw_pct / 100 + 2;
	if (big * p->k * draw_pct / 100 > 8000)   /* (too big to: as it is) */
		return;
	Surface *t = calloc(1, sizeof *t);
	if (!t)
		abort();
	t->w = W, t->h = H;
	t->pm = XCreatePixmap(d, DefaultRootWindow(d), (unsigned)W, (unsigned)H, 32);
	t->pic = XRenderCreatePicture(d, t->pm, XRenderFindStandardFormat(d, PictStandardARGB32), 0, NULL);
	XRenderColor none = {0, 0, 0, 0};
	XRenderFillRectangle(d, PictOpSrc, t->pic, &none, 0, 0, (unsigned)W, (unsigned)H);
	draw_scratch_begin();
	draw_at(0, 0, draw_pct);
	p->s = t, p->off = p->nspace, p->ox = p->oy = o->pad;
}

void paper_pop(Paper *p)
{
	struct Space *o = &p->space[--p->nspace];
	if (!p->s) {
		paper_unclip(p);
		putf(&p->page, "Q\n");   /* (what was set before it is again) */
		p->fillc = p->linec = (RGB){1, 2, 3}, p->width = -1, p->dash = -1, p->clipped = o->clipped;
	} else if (p->off == p->nspace + 1) {
		Surface *t = p->s;
		Display *d = ui_display();
		p->off = 0;
		draw_at_end();
		draw_scratch_end();
		double c = cos(o->turn * M_PI / 180), s = sin(o->turn * M_PI / 180), q = draw_pct / 100.0;
		double hw = (o->w * o->mk / 2 + o->pad) * q, hh = (o->h * o->mk / 2 + o->pad) * q;   /* (its middle, in it) */
		double mx = draw_ox + (o->mx + o->w * o->mk / 2) * q, my = draw_oy + (o->my + o->h * o->mk / 2) * q;   /* (and on the screen) */
		double ex = fabs(c) * hw + fabs(s) * hh, ey = fabs(s) * hw + fabs(c) * hh;
		int x0 = (int)floor(mx - ex) - 1, y0 = (int)floor(my - ey) - 1, W = (int)(2 * ex) + 3, H = (int)(2 * ey) + 3;
		double tx = x0 - mx, ty = y0 - my;
		XTransform m = {{{XDoubleToFixed(c), XDoubleToFixed(s), XDoubleToFixed(c * tx + s * ty + hw)}, {XDoubleToFixed(-s), XDoubleToFixed(c), XDoubleToFixed(-s * tx + c * ty + hh)}, {0, 0, XDoubleToFixed(1)}}};
		XRenderSetPictureTransform(d, t->pic, &m);
		XRenderSetPictureFilter(d, t->pic, FilterBilinear, NULL, 0);
		XRenderComposite(d, PictOpOver, t->pic, None, o->s->pic, 0, 0, 0, 0, x0, y0, (unsigned)W, (unsigned)H);
		XRenderFreePicture(d, t->pic), XFreePixmap(d, t->pm), free(t);
	}
	p->s = o->s, p->ox = o->ox, p->oy = o->oy, p->k = o->k, p->alpha = o->alpha;
	if (!p->s)
		p->mx = o->mx, p->my = o->my, p->mk = o->mk;
}

/* ---------- text ---------- */

static PdfFont *pdf_font(Paper *p, const char *file, int index)
{
	for (int i = 0; i < p->nfont; i++)
		if (p->font[i].index == index && !strcmp(p->font[i].file, file))
			return &p->font[i];
	if (!(p->font = realloc(p->font, (size_t)(p->nfont + 1) * sizeof *p->font)))
		abort();
	PdfFont *f = &p->font[p->nfont++];
	*f = (PdfFont){strdup(file), index, calloc(8192, 1), calloc(65536, 4), calloc(65536, sizeof(float)), object(p)};
	if (!f->used || !f->says || !f->adv)
		abort();
	return f;
}

/* a coloured glyph (an emoji): its picture */
static void picture_of(Paper *p, FT_Face ft, unsigned gid, double x, double y, double size)
{
	if (FT_Load_Glyph(ft, gid, FT_LOAD_COLOR | FT_LOAD_RENDER) != 0)
		return;
	const FT_GlyphSlot g = ft->glyph;
	const FT_Bitmap *bm = &g->bitmap;
	if (bm->pixel_mode != FT_PIXEL_MODE_BGRA || !bm->width || !bm->rows)
		return;
	uint32_t *px = malloc((size_t)bm->width * bm->rows * 4);
	for (unsigned r = 0; px && r < bm->rows; r++)
		for (unsigned c = 0; c < bm->width; c++) {
			const unsigned char *q = bm->buffer + (long)r * bm->pitch + c * 4;
			unsigned a = q[3];
			px[r * bm->width + c] = a ? a << 24 | (q[2] * 255u / a) << 16 | (q[1] * 255u / a) << 8 | q[0] * 255u / a : 0;
		}
	double k = size / ft->size->metrics.y_ppem;
	if (px)
		paper_image(p, x + g->bitmap_left * k, y - g->bitmap_top * k, bm->width * k, bm->rows * k, px, (int)bm->width, (int)bm->rows);
	free(px);
}

static void pdf_text(Paper *p, Face *f, double size, double x, double y, RGB c, const char *s, int len, int up)
{
	FontGlyph g[512];
	int w, n = font_glyphs(f->f, s, len, g, 512, &w), open = -1;
	ink(p, c, 0);
	double e = size / FONT_EM, pen_x = 0, pen_y = 0;
	for (int i = 0; i < n; i++) {
		FT_Face ft = font_face_ft(f->f, g[i].face);
		double gx = g[i].x * e, gy = g[i].y * e;
		if (FT_HAS_COLOR(ft) && !FT_IS_SCALABLE(ft)) {
			if (open >= 0)
				putf(&p->page, ">] TJ ET\n"), open = -1;
			if (!up)
				picture_of(p, ft, g[i].gid, x + gx, y - gy, size);
			continue;
		}
		int index;
		const char *file = font_face_file(f->f, g[i].face, &index);
		PdfFont *pf = pdf_font(p, file, index);
		unsigned id = g[i].gid & 0xffff;
		int fi = (int)(pf - p->font);
		if (!(pf->used[id >> 3] & 1 << (id & 7))) {
			pf->used[id >> 3] |= (unsigned char)(1 << (id & 7));
			FT_Load_Glyph(ft, id, FT_LOAD_NO_SCALE);
			pf->adv[id] = (float)(ft->glyph->advance.x * 1000.0 / (ft->units_per_EM ? ft->units_per_EM : 1000));
			/* (what it says: from its character to the next glyph's; nothing for a second glyph of the same) */
			int from = g[i].cluster, to = len;
			for (int k = 0; k < n; k++)
				to = g[k].cluster > from && g[k].cluster < to ? g[k].cluster : to;
			if (to > from && (!i || g[i - 1].cluster != from))
				pf->says[id] = (uint32_t)p->words.n + 1, put(&p->words, s + from, (size_t)(to - from)), put(&p->words, "", 1);
		}
		if (open != fi || fabs(gy - pen_y) > 1e-3) {
			if (open >= 0)
				putf(&p->page, ">] TJ ET\n");
			putf(&p->page, "BT /F%d ", fi + 1), num(&p->page, size), putf(&p->page, up ? "Tf 0 1 -1 0 " : "Tf 1 0 0 1 ");
			up ? (num(&p->page, x - gy), num(&p->page, p->ph - y + gx)) : (num(&p->page, x + gx), num(&p->page, p->ph - y + gy));
			putf(&p->page, "Tm [<");
			open = fi, pen_x = gx, pen_y = gy;
		} else if (fabs(gx - pen_x) > e / 2) {   /* (not where the last one left it: moved there) */
			putf(&p->page, ">"), num(&p->page, (pen_x - gx) / size * 1000), putf(&p->page, "<");
			pen_x = gx;
		}
		putf(&p->page, "%04X", id);
		pen_x += pf->adv[id] * size / 1000;
	}
	if (open >= 0)
		putf(&p->page, ">] TJ ET\n");
}

void paper_text(Paper *p, Face *f, double size, double x, double y, RGB c, const char *s, int len)
{
	len = len < 0 ? (int)strlen(s) : len;
	if (!f->f || !len)
		return;
	if (!p->s) {
		pdf_text(p, f, size, x, y, c, s, len, 0);
		return;
	}
	double want = size * p->k;
	if (want < 2.5) {   /* (too small to be read: only where it is) */
		double w = face_width(f, size, s, len);
		paper_fill(p, x, y - size * 0.45, w, size * 0.3, (RGB){(unsigned char)((c.r + 510) / 3), (unsigned char)((c.g + 510) / 3), (unsigned char)((c.b + 510) / 3)});
		return;
	}
	font_draw_exact(f->f, p->s, p->ox + x * p->k, p->oy + y * p->k, want, c, s, len);
}

void paper_turned(Paper *p, Face *f, double size, double x, double y, RGB c, const char *s, int len)
{
	len = len < 0 ? (int)strlen(s) : len;
	if (!f->f || !len)
		return;
	if (!p->s) {
		pdf_text(p, f, size, x, y, c, s, len, 1);
		return;
	}
	/* (drawn across in a picture of its own, that turned) */
	double px = size * p->k, a = face_ascent(f, px);
	int W = (int)(face_width(f, px, s, len) * draw_pct / 100) + 4, H = (int)(face_height(f, px) * draw_pct / 100) + 4;
	Display *d = ui_display();
	Picture t = draw_scratch(W, H);
	if (!t)
		return;
	Surface ts = {.pic = t, .w = W, .h = H};
	draw_at(0, 0, draw_pct);
	font_draw_exact(f->f, &ts, 1, a + 1, px, c, s, len);
	draw_at_end();
	XTransform m = {{{0, XDoubleToFixed(-1), XDoubleToFixed(W)}, {XDoubleToFixed(1), 0, 0}, {0, 0, XDoubleToFixed(1)}}};
	XTransform none = {{{XDoubleToFixed(1), 0, 0}, {0, XDoubleToFixed(1), 0}, {0, 0, XDoubleToFixed(1)}}};
	XRenderSetPictureTransform(d, t, &m);
	XRenderComposite(d, PictOpOver, t, None, p->s->pic, 0, 0, 0, 0, dpX(sx(p, x)) - (int)((a + 1) * draw_pct / 100 + 0.5), dpY(sy(p, y)) - W + 1, (unsigned)H, (unsigned)W);
	XRenderSetPictureTransform(d, t, &none);
}

/* ---------- pictures, links ---------- */

static void screen_image(Paper *p, double x, double y, double w, double h, const uint32_t *argb, int iw, int ih)
{
	int x0 = dpX(sx(p, x)), y0 = dpY(sy(p, y)), W = dpX(sx(p, x + w)) - x0, H = dpY(sy(p, y + h)) - y0;
	Display *d = ui_display();
	/* (only what's in sight of it: enlarged, a picture's many times the window) */
	int l = x0 < 0 ? -x0 : 0, t = y0 < 0 ? -y0 : 0, vw = (p->s->w - x0 < W ? p->s->w - x0 : W) - l, vh = (p->s->h - y0 < H ? p->s->h - y0 : H) - t;
	if (W < 1 || H < 1 || vw < 1 || vh < 1)
		return;
	uint32_t *o = malloc((size_t)vw * (size_t)vh * 4);
	if (!o)
		return;
	for (int j = t; j < t + vh; j++) {   /* (each pixel the average of those it covers) */
		int ya = (int)((long)j * ih / H), yz = (int)((long)(j + 1) * ih / H);
		yz = yz > ya ? yz : ya + 1;
		for (int i = l; i < l + vw; i++) {
			int xa = (int)((long)i * iw / W), xz = (int)((long)(i + 1) * iw / W);
			xz = xz > xa ? xz : xa + 1;
			int stepx = (xz - xa + 7) / 8, stepy = (yz - ya + 7) / 8;   /* (64 of them at most: enough to tell) */
			uint32_t a = 0, r = 0, g = 0, b = 0, n = 0;
			for (int v = ya; v < yz; v += stepy)
				for (int u = xa; u < xz; u += stepx) {
					uint32_t c = argb[(size_t)v * (size_t)iw + (size_t)u], ca = c >> 24;
					a += ca, r += (c >> 16 & 255) * ca / 255, g += (c >> 8 & 255) * ca / 255, b += (c & 255) * ca / 255, n++;
				}
			o[(size_t)(j - t) * (size_t)vw + (size_t)(i - l)] = (a / n) << 24 | (r / n) << 16 | (g / n) << 8 | b / n;
		}
	}
	Pixmap pm = XCreatePixmap(d, DefaultRootWindow(d), (unsigned)vw, (unsigned)vh, 32);
	GC gc = XCreateGC(d, pm, 0, NULL);
	XImage *im = XCreateImage(d, NULL, 32, ZPixmap, 0, (char *)o, (unsigned)vw, (unsigned)vh, 32, vw * 4);
	if (im) {
		uint16_t probe = 1;
		im->byte_order = *(unsigned char *)&probe ? LSBFirst : MSBFirst;
		XPutImage(d, pm, gc, im, 0, 0, 0, 0, (unsigned)vw, (unsigned)vh);
		im->data = NULL;
		XDestroyImage(im);
	}
	Picture q = XRenderCreatePicture(d, pm, XRenderFindStandardFormat(d, PictStandardARGB32), 0, NULL);
	XRenderComposite(d, PictOpOver, q, None, p->s->pic, 0, 0, 0, 0, x0 + l, y0 + t, (unsigned)vw, (unsigned)vh);
	XRenderFreePicture(d, q), XFreePixmap(d, pm), XFreeGC(d, gc);
	free(o);
}

void paper_image(Paper *p, double x, double y, double w, double h, const uint32_t *argb, int iw, int ih)
{
	if (iw < 1 || ih < 1 || w <= 0 || h <= 0)
		return;
	if (p->s) {
		screen_image(p, x, y, w, h, argb, iw, ih);
		return;
	}
	size_t n = (size_t)iw * (size_t)ih;
	uint64_t sum = 1469598103934665603ull;
	int clear = 0, i = 0;
	for (size_t k = 0; k < n; k++)
		sum = (sum ^ argb[k]) * 1099511628211ull, clear |= argb[k] >> 24 != 255;
	while (i < p->nimg && (p->img[i].sum != sum || p->img[i].w != iw || p->img[i].h != ih))
		i++;
	if (i == p->nimg) {   /* (one used twice is written once) */
		unsigned char *rgb = malloc(n * 3), *a = malloc(n);
		char d[256];
		int mask = clear ? object(p) : 0, o = object(p);
		if (!rgb || !a)
			abort();
		for (size_t k = 0; k < n; k++)
			rgb[k * 3] = (unsigned char)(argb[k] >> 16), rgb[k * 3 + 1] = (unsigned char)(argb[k] >> 8), rgb[k * 3 + 2] = (unsigned char)argb[k], a[k] = (unsigned char)(argb[k] >> 24);
		if (mask) {
			snprintf(d, sizeof d, "/Type/XObject/Subtype/Image/Width %d/Height %d/ColorSpace/DeviceGray/BitsPerComponent 8", iw, ih);
			stream(p, mask, d, a, n);
		}
		int l = snprintf(d, sizeof d, "/Type/XObject/Subtype/Image/Width %d/Height %d/ColorSpace/DeviceRGB/BitsPerComponent 8", iw, ih);
		if (mask)
			snprintf(d + l, sizeof d - (size_t)l, "/SMask %d 0 R", mask);
		stream(p, o, d, rgb, n * 3);
		free(rgb), free(a);
		if (!(p->img = realloc(p->img, (size_t)(p->nimg + 1) * sizeof *p->img)))
			abort();
		p->img[p->nimg++] = (PdfImage){sum, iw, ih, o};
	}
	putf(&p->page, "q "), num(&p->page, w), putf(&p->page, "0 0 "), num(&p->page, h), num(&p->page, x), num(&p->page, p->ph - y - h), putf(&p->page, "cm /I%d Do Q\n", i + 1);
}

void paper_link(Paper *p, double x, double y, double w, double h, const char *address)
{
	if (p->s || *address == '#')   /* (a place in the document itself: not kept in a PDF) */
		return;
	Buf b = {0};
	x = p->mx + x * p->mk, y = p->my + y * p->mk, w *= p->mk, h *= p->mk;
	num(&b, x), num(&b, p->ph - y - h), num(&b, x + w), num(&b, p->ph - y);
	int o = object(p);
	begin(p, o);
	fprintf(p->out, "<</Type/Annot/Subtype/Link/Rect[%s]/Border[0 0 0]/A<</S/URI/URI(", b.p);
	for (const char *s = address; *s; s++)
		fprintf(p->out, strchr("()\\", *s) ? "\\%c" : "%c", *s);
	fputs(")>>>>\nendobj\n", p->out);
	putf(&p->links, "%d 0 R ", o);
	free(b.p);
}

/* ---------- the fonts, and the end of it ---------- */

static void utf16(Buf *b, const char *s)
{
	for (const unsigned char *u = (const unsigned char *)s; *u;) {
		unsigned c = *u++, n = c < 0x80 ? 0 : c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
		c = n == 3 ? c & 7 : n == 2 ? c & 15 : n == 1 ? c & 31 : c;
		while (n-- && (*u & 0xc0) == 0x80)
			c = c << 6 | (*u++ & 0x3f);
		if (c > 0xffff)
			putf(b, "%04X%04X", 0xd800 + ((c - 0x10000) >> 10), 0xdc00 + ((c - 0x10000) & 0x3ff));
		else
			putf(b, "%04X", c);
	}
}

static void write_font(Paper *p, const PdfFont *f)
{
	hb_blob_t *blob = hb_blob_create_from_file(f->file);
	hb_face_t *face = hb_face_create(blob, (unsigned)f->index & 0xffff), *part = NULL;
	hb_subset_input_t *in = hb_subset_input_create_or_fail();
	int kind = f->index >> 16;   /* (a variable font's: which of its kinds) */
	if (in) {
		hb_set_t *g = hb_subset_input_glyph_set(in);
		hb_set_add(g, 0);
		for (unsigned i = 0; i < 65536; i++)
			if (f->used[i >> 3] >> (i & 7) & 1)
				hb_set_add(g, i);
		hb_subset_input_set_flags(in, HB_SUBSET_FLAGS_RETAIN_GIDS | HB_SUBSET_FLAGS_NO_LAYOUT_CLOSURE | HB_SUBSET_FLAGS_NOTDEF_OUTLINE);
		hb_set_t *drop = hb_subset_input_set(in, HB_SUBSET_SETS_DROP_TABLE_TAG);
		static const char tags[][5] = {"GSUB", "GPOS", "GDEF", "name", "DSIG", "kern", "MATH", "BASE", "JSTF", "STAT", "COLR", "CPAL", "SVG ", "post"};
		for (size_t i = 0; i < sizeof tags / sizeof *tags; i++)
			hb_set_add(drop, HB_TAG(tags[i][0], tags[i][1], tags[i][2], tags[i][3]));
		hb_ot_var_axis_info_t ax[16];
		unsigned na = 16;
		float at[16];
		if (hb_ot_var_get_axis_count(face)) {
			hb_ot_var_get_axis_infos(face, 0, &na, ax);
			for (unsigned i = 0; i < na; i++)
				at[i] = ax[i].default_value;
			unsigned nc = 16;
			if (kind > 0)
				hb_ot_var_named_instance_get_design_coords(face, (unsigned)kind - 1, &nc, at);
			for (unsigned i = 0; i < na; i++)
				hb_subset_input_pin_axis_location(in, face, ax[i].tag, at[i]);
		}
		part = hb_subset_or_fail(face, in);
		hb_subset_input_destroy(in);
	}
	hb_blob_t *data = hb_face_reference_blob(part ? part : face);
	unsigned size = 0;
	const char *bytes = hb_blob_get_data(data, &size);
	int cff = size > 4 && !memcmp(bytes, "OTTO", 4), file = object(p), desc = object(p), cid = object(p), map = object(p);
	char d[256];
	if (cff)
		snprintf(d, sizeof d, "/Subtype/OpenType");
	else
		snprintf(d, sizeof d, "/Length1 %u", size);
	stream(p, file, d, bytes, size);
	/* (its name: the font's own, and six letters that say it's only some of it) */
	char name[64] = "", tag[8];
	unsigned nl = sizeof name;
	hb_ot_name_get_utf8(face, HB_OT_NAME_ID_POSTSCRIPT_NAME, HB_LANGUAGE_INVALID, &nl, name);
	char *o = name;
	for (char *q = name; *q; q++)
		if (*q > ' ' && *q < 127 && !strchr("()<>[]{}/%#", *q))
			*o++ = *q;
	*o = 0;
	for (int i = 0, k = f->obj * 7919; i < 6; i++, k /= 26)
		tag[i] = (char)('A' + k % 26);
	tag[6] = 0;
	hb_font_t *font = hb_font_create(face);
	hb_font_extents_t ex = {0};
	double em = 1000.0 / hb_face_get_upem(face);
	hb_font_get_h_extents(font, &ex);
	hb_position_t cap = 0;
	hb_ot_metrics_get_position(font, HB_OT_METRICS_TAG_CAP_HEIGHT, &cap);
	begin(p, desc);
	fprintf(p->out, "<</Type/FontDescriptor/FontName/%s+%s/Flags 4/FontBBox[-500 -400 1500 1200]/ItalicAngle 0/Ascent %d/Descent %d/CapHeight %d/StemV 80/FontFile%d %d 0 R>>\nendobj\n",
	        tag, *name ? name : "Font", (int)(ex.ascender * em), (int)(ex.descender * em), cap ? (int)(cap * em) : 700, cff ? 3 : 2, file);
	hb_font_destroy(font);
	begin(p, cid);
	fprintf(p->out, "<</Type/Font/Subtype/CIDFontType%d/BaseFont/%s+%s/CIDSystemInfo<</Registry(Adobe)/Ordering(Identity)/Supplement 0>>/FontDescriptor %d 0 R%s/DW 1000/W[",
	        cff ? 0 : 2, tag, *name ? name : "Font", desc, cff ? "" : "/CIDToGIDMap/Identity");
	for (int i = 0; i < 65536; i++)
		if (f->used[i >> 3] >> (i & 7) & 1) {
			Buf b = {0};
			num(&b, f->adv[i]);
			fprintf(p->out, "%d[%.*s]", i, (int)b.n - 1, b.p);
			free(b.p);
		}
	fputs("]>>\nendobj\n", p->out);
	Buf m = {0};
	putf(&m, "/CIDInit /ProcSet findresource begin 12 dict begin begincmap /CIDSystemInfo <</Registry(Adobe)/Ordering(UCS)/Supplement 0>> def\n"
	         "/CMapName /Adobe-Identity-UCS def /CMapType 2 def 1 begincodespacerange <0000> <FFFF> endcodespacerange\n");
	int ids[65536], n = 0;
	for (int i = 0; i < 65536; i++)
		if (f->says[i])
			ids[n++] = i;
	for (int i = 0; i < n; i += 100) {
		int k = n - i > 100 ? 100 : n - i;
		putf(&m, "%d beginbfchar\n", k);
		for (int j = i; j < i + k; j++)
			putf(&m, "<%04X> <", ids[j]), utf16(&m, p->words.p + f->says[ids[j]] - 1), putf(&m, ">\n");
		putf(&m, "endbfchar\n");
	}
	putf(&m, "endcmap CMapName currentdict /CMap defineresource pop end end\n");
	stream(p, map, "", m.p, m.n);
	free(m.p);
	begin(p, f->obj);
	fprintf(p->out, "<</Type/Font/Subtype/Type0/BaseFont/%s+%s/Encoding/Identity-H/DescendantFonts[%d 0 R]/ToUnicode %d 0 R>>\nendobj\n", tag, *name ? name : "Font", cid, map);
	hb_blob_destroy(data), hb_face_destroy(part), hb_face_destroy(face), hb_blob_destroy(blob);
}

int paper_done(Paper *p)
{
	page_end(p);
	for (int i = 0; i < p->nfont; i++)
		write_font(p, &p->font[i]);
	begin(p, 3);
	fputs("<</ProcSet[/PDF/Text/ImageC/ImageB]/Font<<", p->out);
	for (int i = 0; i < p->nfont; i++)
		fprintf(p->out, "/F%d %d 0 R", i + 1, p->font[i].obj);
	fputs(">>/XObject<<", p->out);
	for (int i = 0; i < p->nimg; i++)
		fprintf(p->out, "/I%d %d 0 R", i + 1, p->img[i].obj);
	fputs(">>/ExtGState<<", p->out);
	for (int i = 0; i < p->nalpha; i++)
		fprintf(p->out, "/G%d<</ca %d.%02d/CA %d.%02d>>", i + 1, p->alphas[i] / 100, p->alphas[i] % 100, p->alphas[i] / 100, p->alphas[i] % 100);
	fputs(">>>>\nendobj\n", p->out);
	begin(p, 2);
	fprintf(p->out, "<</Type/Pages/Count %d/Kids[", p->npage);
	for (int i = 0; i < p->npage; i++)
		fprintf(p->out, "%d 0 R%s", p->pages[i], i % 12 == 11 ? "\n" : " ");
	fputs("]>>\nendobj\n", p->out);
	begin(p, 1);
	fputs("<</Type/Catalog/Pages 2 0 R>>\nendobj\n", p->out);
	int info = object(p);
	time_t t = time(NULL);
	char when[32];
	strftime(when, sizeof when, "%Y%m%d%H%M%SZ", gmtime(&t));
	begin(p, info);
	fputs("<</Title", p->out), text_string(p->out, p->title);
	fprintf(p->out, "/Creator(%s)/Producer(Deskpad)/CreationDate(D:%s)>>\nendobj\n", p->program, when);
	long at = ftell(p->out);
	fprintf(p->out, "xref\n0 %d\n0000000000 65535 f \n", p->nobj + 1);
	for (int i = 1; i <= p->nobj; i++)
		fprintf(p->out, p->at[i] ? "%010ld 00000 n \n" : "%010ld 65535 f \n", p->at[i]);
	fprintf(p->out, "trailer\n<</Size %d/Root 1 0 R/Info %d 0 R>>\nstartxref\n%ld\n%%%%EOF\n", p->nobj + 1, info, at);
	int bad = p->bad || ferror(p->out);
	bad |= fclose(p->out) != 0;
	if (bad)
		unlink(p->path);
	paper_free(p);
	return bad ? -1 : 0;
}
