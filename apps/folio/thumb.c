/* deskpad-folio --thumbnail IN OUT SIZE: a document's first page as a thumbnail, for Explorer's Preview Pane (called as
 * deskpad-media's is: common/thumbs.h). A PDF's, a DjVu's or a comic's, drawn as Folio shows it; of an office document,
 * the little picture of itself that it was saved with, when it was. No window, and no X. */
#include "../../common/i18n.h"
#include "../../common/imgio.h"
#include "../../common/sys.h"
#include "../../common/thumbs.h"
#include "../../common/util.h"
#include "../write/files.h"
#include "folio.h"
#include "pdf.h"

#include <math.h>
#include <sys/resource.h>
#include <sys/stat.h>

#define MOST (256LL << 20)   /* (a PDF is read whole) */

/* 0xAARRGGBB to the bytes a thumbnail's written from */
static int saved(uint32_t *px, int w, int h, const char *out, const char *in, long long mtime)
{
	uint8_t *b = (uint8_t *)px;
	for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
		uint32_t p = px[i];
		b[4 * i] = p >> 16 & 255, b[4 * i + 1] = p >> 8 & 255, b[4 * i + 2] = p & 255, b[4 * i + 3] = 255;
	}
	return thumbs_save(out, b, in, mtime, &(Thumb){.w = w, .h = h}) == 0 ? 0 : 1;
}

/* a page w x h points big, drawn no more than `size` pixels a side */
static int page_saved(const Source *s, double w, double h, int size, const char *out, const char *in, long long mtime)
{
	double big = fmax(w, h);
	if (!(w > 0 && h > 0 && big < 1e6))
		return 1;
	double k = size / big;
	if (s->kind == SRC_COMIC)   /* (a picture isn't made bigger than it is) */
		k = fmin(k, 96 / 72.0);
	int pw = imax(1, (int)lround(w * k)), ph = imax(1, (int)lround(h * k));
	uint32_t *px = s->render(0, k, 0, 0, pw, ph);
	int r = px ? saved(px, pw, ph, out, in, mtime) : 1;
	free(px);
	return r;
}

static int pdf_thumb(FILE *f, long long n, int size, const char *out, const char *in, long long mtime)
{
	if (!pop_have())
		return THUMBS_NOT_NOW;
	uint8_t *d = malloc((size_t)n + 1);
	int why, r = 1;
	rewind(f);
	size_t got = d ? fread(d, 1, (size_t)n, f) : 0;
	Pdf *p = got ? pdf_open(d, got, "", &why) : NULL;
	if (p && pdf_pages(p) > 0) {
		static const Source src = {.kind = SRC_PDF, .render = pop_render};
		double w = 0, h = 0;
		pdf_page_size(pdf_page(p, 0), &w, &h);
		pop_load(d, got, ""), d = NULL;   /* (the bytes are its now) */
		r = page_saved(&src, w, h, size, out, in, mtime);
		pop_close();
	}
	pdf_free(p), free(d);
	return r;
}

/* an office document's own picture of itself; -1: it isn't one (a comic, then) */
static int office_thumb(const char *in, int size, const char *out, long long mtime)
{
	static const char *const names[] = {"Thumbnails/thumbnail.png", "docProps/thumbnail.jpeg", "docProps/thumbnail.jpg", "docProps/thumbnail.png"};
	static const char *const marks[] = {"mimetype", "[Content_Types].xml", "META-INF/container.xml"};
	Zip z;
	ZipIn e;
	int r = -1;
	if (zip_open(&z, in) != 0)
		return 1;
	for (int i = 0; i < LEN(marks); i++)
		if (zip_entry(&z, marks[i], &e) == 0)
			zip_end(&e), r = 1;
	for (int i = 0; i < LEN(names) && r == 1; i++) {
		if (zip_entry(&z, names[i], &e) != 0)
			continue;
		zip_end(&e);
		size_t n = 0;
		char err[200];
		Image im = {0}, to = {0};
		uint8_t *d = zip_whole(&z, names[i], &n);
		if (d && imgio_load_mem(d, n, &im, err, sizeof err) == 0) {
			double k = fmin(1, (double)size / imax(im.w, im.h));
			if (k >= 1)
				r = saved(im.px, im.w, im.h, out, in, mtime);
			else if (imgio_scale(&to, &im, imax(1, (int)(im.w * k)), imax(1, (int)(im.h * k)), 1) == 0)
				r = saved(to.px, to.w, to.h, out, in, mtime);
		}
		img_free(&im), img_free(&to), free(d);
	}
	zip_close(&z);
	return r;
}

int thumb_main(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "usage: deskpad-folio --thumbnail IN OUT SIZE\n");
		return 2;
	}
	/* (a file only being looked at in a folder: what never ends, or wants all the memory, is stopped) */
	struct rlimit cpu = {10, 11};
	setrlimit(RLIMIT_CPU, &cpu);
#ifndef __SANITIZE_ADDRESS__   /* (AddressSanitizer's own shadow memory is far more than that) */
	struct rlimit mem = {2048UL << 20, 2048UL << 20};
	setrlimit(RLIMIT_AS, &mem);
#endif
	const char *in = argv[0], *out = argv[1];
	int size = clampi(atoi(argv[2]), 16, 1024), r = 1;
	struct stat st;
	uint8_t head[1024];
	char err[400];
	FILE *f = sys_open_file(in, MOST);
	size_t n = f ? fread(head, 1, sizeof head, f) : 0;
	if (n >= 8 && fstat(fileno(f), &st) == 0) {
		const Source *s = NULL;
		if (memmem(head, n, "%PDF-", 5))
			r = pdf_thumb(f, st.st_size, size, out, in, (long long)st.st_mtime);
		else if (!memcmp(head, "AT&TFORM", 8)) {
			s = djvu_open(in, err, sizeof err);
			if (!djvu_have())
				r = THUMBS_NOT_NOW;
		}
		else if (!memcmp(head, "PK\3\4", 4) && (r = office_thumb(in, size, out, (long long)st.st_mtime)) < 0)
			r = 1, s = comic_open(in, err, sizeof err);
		if (s) {
			double w = 0, h = 0;
			s->size(0, &w, &h);
			r = s->pages() > 0 ? page_saved(s, w, h, size, out, in, (long long)st.st_mtime) : 1;
			s->close();
		}
	}
	if (f)
		fclose(f);
	return r;
}
