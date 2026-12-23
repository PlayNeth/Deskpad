/* Comics (.cbz: pictures in a zip) and pictures by themselves, a TIFF's pages each one; and DjVu, through DjVuLibre when it's there. */
#include "source.h"
#include "../../common/i18n.h"
#include "../../common/imgio.h"
#include "../../common/util.h"
#include "../write/files.h"

#include <ctype.h>
#include <dlfcn.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

typedef struct { char *name; int w, h; double pw, ph; uint32_t ifd; } Leaf;
static Leaf *leaf;
static int nleaf;
static Zip zip;
static int zipped;
static uint8_t *whole_;
static size_t nwhole;
static Image shown;                      /* (the worker's: the last page unpacked) */
static int shown_page = -1;

static void *grown(void *p, size_t n)
{
	if (!(p = realloc(p, n ? n : 1)))
		abort();
	return p;
}

static int pages(void) { return nleaf; }
static void size(int i, double *w, double *h)
{
	*w = i >= 0 && i < nleaf ? leaf[i].pw : 612, *h = i >= 0 && i < nleaf ? leaf[i].ph : 792;
}

static int unpacked(int i, Image *im)
{
	char err[200];
	size_t n = nwhole;
	uint8_t *d = whole_;
	if (zipped)
		d = zip_whole(&zip, leaf[i].name, &n);
	else if (leaf[i].ifd) {   /* (a TIFF whose first page is this one: that's all its start says) */
		d = grown(NULL, n), memcpy(d, whole_, n);
		for (int k = 0; k < 4; k++)
			d[4 + k] = d[0] == 'I' ? (uint8_t)(leaf[i].ifd >> (8 * k)) : (uint8_t)(leaf[i].ifd >> (24 - 8 * k));
	}
	int bad = !d || imgio_load_mem(d, n, im, err, sizeof err);
	if (d != whole_)
		free(d);
	return bad ? -1 : 0;
}

static uint32_t *render(int i, double scale, int x, int y, int w, int h)
{
	uint32_t *px = malloc((size_t)w * (size_t)h * 4);
	if (!px)
		return NULL;
	memset(px, 0xff, (size_t)w * (size_t)h * 4);
	if (i != shown_page) {
		img_free(&shown), shown_page = -1;
		if (unpacked(i, &shown) != 0)
			return px;
		shown_page = i;
	}
	int W = (int)(leaf[i].pw * scale + 0.5), H = (int)(leaf[i].ph * scale + 0.5);
	double kx = (double)shown.w / W, ky = (double)shown.h / H;
	/* only the part that's wanted, with a little round it for its edges to be right */
	int sx = (int)fmax(floor(x * kx) - 4, 0), sy = (int)fmax(floor(y * ky) - 4, 0), ex = (int)fmin(ceil((x + w) * kx) + 4, shown.w), ey = (int)fmin(ceil((y + h) * ky) + 4, shown.h);
	if (ex <= sx || ey <= sy)
		return px;
	Image part = {0}, big = {0};
	int dw = (int)lround((ex - sx) / kx), dh = (int)lround((ey - sy) / ky), ox = (int)lround(sx / kx), oy = (int)lround(sy / ky);
	dw = dw < 1 ? 1 : dw, dh = dh < 1 ? 1 : dh;
	if (img_crop(&part, &shown, sx, sy, ex - sx, ey - sy) == 0 && imgio_scale(&big, &part, dw, dh, 1) == 0)
		for (int r = 0; r < h; r++) {
			int q = r + y - oy;
			for (int c = 0; q >= 0 && q < big.h && c < w; c++) {
				int p = c + x - ox;
				if (p >= 0 && p < big.w)
					px[(size_t)r * (size_t)w + (size_t)c] = big.px[(size_t)q * (size_t)big.w + (size_t)p] | 0xff000000u;
			}
		}
	img_free(&part), img_free(&big);
	return px;
}

static void close_(void)
{
	for (int i = 0; i < nleaf; i++)
		free(leaf[i].name);
	free(leaf), free(whole_), img_free(&shown);
	if (zipped)
		zip_close(&zip);
	leaf = NULL, whole_ = NULL, nleaf = zipped = 0, shown_page = -1;
}

static int by_name(const void *a, const void *b) { return i18n_natural(((const Leaf *)a)->name, ((const Leaf *)b)->name); }

static void sized(Leaf *f, double dpi)
{
	f->w = f->w < 1 ? 1 : f->w > 100000 ? 100000 : f->w, f->h = f->h < 1 ? 1 : f->h > 100000 ? 100000 : f->h;
	f->pw = f->w * 72.0 / dpi, f->ph = f->h * 72.0 / dpi;
}

static uint32_t tiff_num(const uint8_t *d, size_t n, size_t at, int k)
{
	uint32_t v = 0;
	if (at + (size_t)k > n)
		return 0;
	for (int i = 0; i < k; i++)
		v |= (uint32_t)d[at + (size_t)i] << (d[0] == 'I' ? 8 * i : 8 * (k - 1 - i));
	return v;
}

static void tiff(void)   /* (its pages: each one's place, size and dots an inch) */
{
	uint32_t at = tiff_num(whole_, nwhole, 4, 4);
	for (int seen = 0; at && at + 2 < nwhole && seen < 5000; seen++) {   /* (its pages can be in any order in it) */
		int k = (int)tiff_num(whole_, nwhole, at, 2), sub = 0;
		Leaf f = {.ifd = at};
		double dpi = 96, unit = 2, res = 0;
		for (int i = 0; i < k; i++) {
			size_t e = at + 2 + (size_t)i * 12;
			uint32_t tag = tiff_num(whole_, nwhole, e, 2), type = tiff_num(whole_, nwhole, e + 2, 2), v = tiff_num(whole_, nwhole, e + 8, type == 3 ? 2 : 4);
			if (tag == 256) f.w = (int)(v & 0x7fffffff);
			else if (tag == 257) f.h = (int)(v & 0x7fffffff);
			else if (tag == 254) sub = v & 1;   /* (a small one of another) */
			else if (tag == 296) unit = v;
			else if (tag == 282 && tiff_num(whole_, nwhole, v + 4, 4)) res = (double)tiff_num(whole_, nwhole, v, 4) / tiff_num(whole_, nwhole, v + 4, 4);
		}
		if (res > 20 && res < 5000)
			dpi = unit == 3 ? res * 2.54 : unit == 2 ? res : 96;
		if (!sub && f.w > 0 && f.h > 0) {
			for (int i = 0; i < nleaf; i++)   /* (round in a ring) */
				if (leaf[i].ifd == at)
					return;
			sized(&f, dpi), f.name = strdup("");
			leaf = grown(leaf, (size_t)(nleaf + 1) * sizeof *leaf), leaf[nleaf++] = f;
		}
		at = tiff_num(whole_, nwhole, at + 2 + (size_t)k * 12, 4);
	}
}

static void jpeg_dpi(const uint8_t *d, size_t n, double *dpi)
{
	if (n > 18 && !memcmp(d + 6, "JFIF", 4)) {
		int u = d[13], x = d[14] << 8 | d[15];
		if (u && x > 20 && x < 5000)
			*dpi = u == 2 ? x * 2.54 : x;
	}
}

static int is_picture(const char *name)
{
	static const char *const exts[] = {".jpg", ".jpeg", ".png", ".webp", ".gif", ".bmp", ".avif", ".jxl", ".tif", ".tiff"};
	const char *e = strrchr(name, '.'), *b = strrchr(name, '/');
	if (!e || !strncmp(name, "__MACOSX/", 9) || (b ? b[1] : name[0]) == '.')
		return 0;
	for (unsigned i = 0; i < sizeof exts / sizeof *exts; i++)
		if (!strcasecmp(e, exts[i]))
			return 1;
	return 0;
}

static const Source comic = {SRC_COMIC, pages, size, render, NULL, NULL, close_}, picture = {SRC_PICTURE, pages, size, render, NULL, NULL, close_};

const Source *comic_open(const char *path, char *err, size_t n)
{
	close_();
	if (zip_open(&zip, path) == 0) {
		zipped = 1;
		const uint8_t *m = zip.map;   /* (its names, from its own list of them) */
		size_t at = zip.dir;
		for (unsigned i = 0; i < zip.n && at + 46 <= zip.size && !memcmp(m + at, "PK\1\2", 4); i++) {
			size_t k = (size_t)(m[at + 28] | m[at + 29] << 8), x = (size_t)(m[at + 30] | m[at + 31] << 8), c = (size_t)(m[at + 32] | m[at + 33] << 8);
			if (at + 46 + k > zip.size)
				break;
			char *s = strndup((const char *)m + at + 46, k);
			if (s && is_picture(s)) {
				Leaf f = {.name = s};
				ZipIn in;
				uint8_t head[65536];
				size_t got = 0, r;
				const char *kind;
				if (zip_entry(&zip, s, &in) == 0) {
					while (got < sizeof head && (r = zip_read(&in, (char *)head + got, sizeof head - got)) > 0)
						got += r;
					zip_end(&in);
				}
				if (got && !pic_kind(head, got, &kind, &f.w, &f.h)) {   /* (another kind: unpacked to know) */
					Image im = {0};
					char e[200];
					size_t z = 0;
					uint8_t *d = zip_whole(&zip, s, &z);
					if (d && imgio_load_mem(d, z, &im, e, sizeof e) == 0)
						f.w = im.w, f.h = im.h;
					img_free(&im), free(d);
				}
				if (f.w > 0) {
					sized(&f, 96);
					leaf = grown(leaf, (size_t)(nleaf + 1) * sizeof *leaf), leaf[nleaf++] = f, s = NULL;
				}
			}
			free(s);
			at += 46 + k + x + c;
		}
		if (nleaf)
			qsort(leaf, (size_t)nleaf, sizeof *leaf, by_name);
	} else {
		FILE *f = fopen(path, "re");
		if (f) {
			fseek(f, 0, SEEK_END);
			long k = ftell(f);
			rewind(f);
			if (k > 0 && k < 1L << 31) {
				whole_ = grown(NULL, (size_t)k), nwhole = fread(whole_, 1, (size_t)k, f);
				if (nwhole > 8 && (!memcmp(whole_, "II*\0", 4) || !memcmp(whole_, "MM\0*", 4)))
					tiff();
				if (!nleaf) {
					Leaf g = {.name = strdup("")};
					double dpi = 96;
					leaf = grown(leaf, sizeof *leaf), leaf[0] = g;
					if (unpacked(0, &shown) == 0) {
						g.w = shown.w, g.h = shown.h, shown_page = 0;
						jpeg_dpi(whole_, nwhole, &dpi);
						sized(&g, dpi), leaf[0] = g, nleaf = 1;
					} else
						free(g.name);
				}
			}
			fclose(f);
		}
	}
	if (!nleaf) {
		setf(err, n, "%s", zipped ? _("There are no pictures in this file.") : _("This kind of file can't be opened here."));
		close_();
		return NULL;
	}
	return zipped ? &comic : &picture;
}

/* ---------- DjVu ---------- */

typedef void *Exp;
static int is_pair(Exp e) { return e && !((size_t)e & 3); }
static Exp car(Exp e) { return is_pair(e) ? ((Exp *)e)[0] : NULL; }
static Exp cdr(Exp e) { return is_pair(e) ? ((Exp *)e)[1] : NULL; }
static int num(Exp e) { return ((size_t)e & 3) == 3 ? (int)(size_t)e >> 2 : 0; }

typedef struct { int width, height, dpi, rotation, version; } DInfo;
typedef struct { int x, y; unsigned w, h; } DRect;
static struct {
	int tried;
	void *(*context)(const char *), (*context_free)(void *);
	void *(*open)(void *, const char *, int);
	void *(*job)(void *), *(*page_job)(void *);
	int (*status)(void *);
	void (*release)(void *);
	void *(*wait)(void *);
	void (*pop)(void *);
	int (*count)(void *), (*info)(void *, int, DInfo *, unsigned);
	void *(*page)(void *, int);
	void *(*format)(int, int, unsigned *);
	void (*order)(void *, int), (*topdown)(void *, int), (*format_free)(void *);
	int (*render)(void *, int, const DRect *, const DRect *, const void *, unsigned long, char *);
	Exp (*text)(void *, int, const char *), (*outline)(void *);
	const char *(*str)(Exp), *(*name)(Exp);
	int (*is_str)(Exp);
	void (*letgo)(void *, Exp);
} d;
static void *dctx, *ddoc;
static DInfo *dinfo;
static int ndinfo;

static int djvu_have(void)
{
	if (!d.tried) {
		d.tried = -1;
		void *h = dlopen("libdjvulibre.so.21", RTLD_NOW | RTLD_LOCAL);
		int ok = h != NULL;
#define SYM(f, name) ok = ok && (*(void **)&d.f = dlsym(h, name)) != NULL
		SYM(context, "ddjvu_context_create"), SYM(context_free, "ddjvu_context_release"), SYM(open, "ddjvu_document_create_by_filename_utf8"), SYM(job, "ddjvu_document_job"), SYM(page_job, "ddjvu_page_job");
		SYM(status, "ddjvu_job_status"), SYM(release, "ddjvu_job_release"), SYM(wait, "ddjvu_message_wait"), SYM(pop, "ddjvu_message_pop"), SYM(count, "ddjvu_document_get_pagenum");
		SYM(info, "ddjvu_document_get_pageinfo_imp"), SYM(page, "ddjvu_page_create_by_pageno"), SYM(format, "ddjvu_format_create"), SYM(order, "ddjvu_format_set_row_order"), SYM(topdown, "ddjvu_format_set_y_direction");
		SYM(format_free, "ddjvu_format_release"), SYM(render, "ddjvu_page_render"), SYM(text, "ddjvu_document_get_pagetext"), SYM(outline, "ddjvu_document_get_outline"), SYM(str, "miniexp_to_str"), SYM(name, "miniexp_to_name"), SYM(is_str, "miniexp_stringp"), SYM(letgo, "ddjvu_miniexp_release");
#undef SYM
		if (ok)
			d.tried = 1;
	}
	return d.tried > 0;
}

enum { DJ_OK = 2 };
static int settled(void *job)
{
	int s;
	while ((s = d.status(job)) < DJ_OK)
		(void)d.wait(dctx), d.pop(dctx);
	return s == DJ_OK;
}

static int dpages(void) { return ndinfo; }
static void dsize(int i, double *w, double *h)
{
	DInfo o = i >= 0 && i < ndinfo ? dinfo[i] : (DInfo){.width = 850, .height = 1100, .dpi = 100};
	double k = 72.0 / (o.dpi > 20 ? o.dpi : 300);
	*w = (o.rotation & 1 ? o.height : o.width) * k, *h = (o.rotation & 1 ? o.width : o.height) * k;
}

static void *dpage;
static int dpage_at = -1;
static uint32_t *drender(int i, double scale, int x, int y, int w, int h)
{
	uint32_t *px = malloc((size_t)w * (size_t)h * 4);
	unsigned mask[4] = {0xff0000, 0xff00, 0xff, 0xff000000};
	if (!px)
		return NULL;
	memset(px, 0xff, (size_t)w * (size_t)h * 4);
	if (dpage_at != i) {
		if (dpage)
			d.release(d.page_job(dpage));
		dpage = d.page(ddoc, i), dpage_at = i;
	}
	if (!dpage || !settled(d.page_job(dpage)))
		return px;
	double pw, ph;
	dsize(i, &pw, &ph);
	DRect all = {0, 0, (unsigned)(pw * scale + 0.5), (unsigned)(ph * scale + 0.5)}, r = {x, y, (unsigned)w, (unsigned)h};
	void *f = d.format(3, 4, mask);   /* (RGBMASK32) */
	if (f) {
		d.order(f, 1), d.topdown(f, 1);
		d.render(dpage, 0, &all, &r, f, (unsigned long)w * 4, (char *)px);
		d.format_free(f);
	}
	for (size_t k = 0; k < (size_t)w * (size_t)h; k++)
		px[k] |= 0xff000000u;
	return px;
}

typedef struct { PageText *t; size_t nt, ct; int cg; double k, h; } Gather;
static void letter(Gather *q, const char *s, int n, float x, float y, float w, float h)
{
	PageText *t = q->t;
	if (q->nt + (size_t)n + 1 > q->ct)
		t->t = grown(t->t, q->ct = (q->nt + (size_t)n + 1) * 2 + 256);
	if (t->n == q->cg)
		t->g = grown(t->g, (size_t)(q->cg = q->cg * 2 + 128) * sizeof *t->g);
	t->g[t->n++] = (Letter){(int)q->nt, x, y, w, h};
	memcpy(t->t + q->nt, s, (size_t)n), q->nt += (size_t)n, t->t[q->nt] = 0;
}
static void words_in(Gather *q, Exp e, int deep)   /* (kind x0 y0 x1 y1 "text" or more of them) */
{
	int v[4];
	Exp r = cdr(e);
	if (!is_pair(e) || deep > 20)
		return;
	const char *kind = d.name(car(e));
	for (int i = 0; i < 4; i++, r = cdr(r))
		v[i] = num(car(r));
	for (; is_pair(r); r = cdr(r)) {
		Exp a = car(r);
		if (!d.is_str(a)) {
			words_in(q, a, deep + 1);
			continue;
		}
		const char *s = d.str(a);
		int n = 0, i = 0;
		for (const char *c = s; *c; c++)
			n += ((unsigned char)*c & 0xc0) != 0x80;
		float x = (float)(v[0] * q->k), w = (float)((v[2] - v[0]) * q->k), y = (float)(q->h - v[3] * q->k), h = (float)((v[3] - v[1]) * q->k);
		while (*s && n) {
			int m = 1;
			while (((unsigned char)s[m] & 0xc0) == 0x80)
				m++;
			letter(q, s, m, x + w * (float)i / (float)n, y, w / (float)n, h), s += m, i++;
		}
	}
	if (q->t->n && kind && (!strcmp(kind, "word") || !strcmp(kind, "line") || !strcmp(kind, "para"))) {
		Letter g = q->t->g[q->t->n - 1];
		letter(q, !strcmp(kind, "word") ? " " : "\n", 1, g.x + g.w, g.y, 0, g.h);
	}
}
static PageText *dtext(int i)
{
	Gather q = {.t = calloc(1, sizeof(PageText))};
	double w;
	if (!q.t)
		abort();
	dsize(i, &w, &q.h), q.k = 72.0 / (dinfo[i].dpi > 20 ? dinfo[i].dpi : 300);
	Exp e;
	while ((e = d.text(ddoc, i, "word")) == (Exp)(size_t)2)   /* (not known yet) */
		(void)d.wait(dctx), d.pop(dctx);
	words_in(&q, e, 0);
	if (e)
		d.letgo(ddoc, e);
	if (!q.t->t)
		q.t->t = strdup("");
	return q.t;
}

static void dclose(void)
{
	if (dpage)
		d.release(d.page_job(dpage));
	if (ddoc)
		d.release(d.job(ddoc));
	if (dctx)
		d.context_free(dctx);
	free(dinfo);
	dpage = ddoc = dctx = NULL, dpage_at = -1, dinfo = NULL, ndinfo = 0;
}

static const Source djvu = {SRC_DJVU, dpages, dsize, drender, dtext, NULL, dclose};

static void outline_in(Exp e, int level, Entry_ **l, int *n)
{
	for (; is_pair(e) && *n < 20000 && level < 20; e = cdr(e)) {
		Exp o = car(e), t = car(o), to = car(cdr(o));
		if (!d.is_str(t))
			continue;
		const char *u = d.is_str(to) ? d.str(to) : "";
		*l = grown(*l, (size_t)(*n + 1) * sizeof **l);
		(*l)[(*n)++] = (Entry_){.title = strdup(d.str(t)), .level = level, .page = *u == '#' && isdigit((unsigned char)u[1]) ? atoi(u + 1) - 1 : -1};
		outline_in(cdr(cdr(o)), level + 1, l, n);
	}
}
Entry_ *djvu_contents(int *n)   /* (before the worker has begun with it) */
{
	Entry_ *l = NULL;
	Exp e;
	*n = 0;
	while ((e = d.outline(ddoc)) == (Exp)(size_t)2)
		(void)d.wait(dctx), d.pop(dctx);
	outline_in(cdr(e), 0, &l, n);
	return l;
}

const Source *djvu_open(const char *path, char *err, size_t n)
{
	if (!djvu_have()) {
		setf(err, n, "%s", _("To open DjVu documents, install djvulibre."));
		return NULL;
	}
	dclose();
	dctx = d.context("deskpad-folio"), ddoc = dctx ? d.open(dctx, path, 0) : NULL;
	if (ddoc && settled(d.job(ddoc))) {
		int k = d.count(ddoc);
		dinfo = calloc((size_t)(k > 0 ? k : 1), sizeof *dinfo);
		for (int i = 0; dinfo && i < k; i++) {
			int s;
			while ((s = d.info(ddoc, i, &dinfo[i], sizeof *dinfo)) < DJ_OK)
				(void)d.wait(dctx), d.pop(dctx);
			if (s != DJ_OK || dinfo[i].width < 1)
				dinfo[i] = (DInfo){.width = 850, .height = 1100, .dpi = 100};
		}
		ndinfo = dinfo ? k : 0;
	}
	if (!ndinfo) {
		setf(err, n, "%s", _("The file is damaged, or isn't what its name says."));
		dclose();
		return NULL;
	}
	return &djvu;
}
