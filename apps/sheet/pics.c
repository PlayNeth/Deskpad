/* Pictures over the cells: drawn, put in from a file, and copied and pasted (charts too). What's done to them with the
 * mouse is as with charts (chartui.c). */
#define _GNU_SOURCE   /* (memfd_create) */
#include "../../common/browse.h"
#include "../../common/clip.h"
#include "../../common/i18n.h"
#include "../../common/image.h"
#include "sheet.h"

#include <math.h>
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define OWN "application/x-deskpad-sheet-picture"   /* (what's below, for there are programs that give what they have whatever they're asked for; and its file's bytes, of whatever kind) */
static const char mark[] = "Deskpad Sheet's picture\n";
enum { MARK_N = sizeof mark - 1 };

/* ---------- drawn ---------- */

static const uint32_t *pixels(Pic *p)   /* (unpacked the first time; NULL: it can't be) */
{
	char at[64];
	Image im;
	if (p->px || p->bad)
		return p->px;
	p->bad = 1;
	int fd = pic_known(p) ? memfd_create("picture", MFD_CLOEXEC) : -1;   /* (the reader takes a file) */
	if (fd < 0)
		return NULL;
	snprintf(at, sizeof at, "/proc/self/fd/%d", fd);
	int ok = write(fd, p->data, p->n) == (ssize_t)p->n && image_load(at, &im) == 0;
	close(fd);
	if (!ok)
		return NULL;
	for (size_t i = 0; i < (size_t)im.w * (size_t)im.h; i++) {   /* (premultiplied: back to straight) */
		uint32_t c = im.px[i], a = c >> 24;
		if (a && a < 255) {
			uint32_t r = (c >> 16 & 255) * 255 / a, g = (c >> 8 & 255) * 255 / a, b = (c & 255) * 255 / a;
			im.px[i] = a << 24 | (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b);
		}
	}
	p->pw = im.w, p->ph = im.h, p->bad = 0;
	return p->px = im.px;
}

/* as it's shown: what's cut off it gone (or nothing round it, where that's less than none), turned over, and made smaller
 * so many times (by), for a screen that's far smaller than it: a photograph's too large to be gone through at each
 * drawing. It's kept for the next time */
static const uint32_t *shown(const Chart *c, int *w, int *h, double wide, double tall)   /* (as large as it'll be: 0 for all there is of it) */
{
	Pic *p = c->pic;
	const uint32_t *px = pixels(p);
	if (!px)
		return NULL;
	int x0 = (int)lround(c->crop[0] * p->pw), y0 = (int)lround(c->crop[1] * p->ph), W = p->pw - x0 - (int)lround(c->crop[2] * p->pw), H = p->ph - y0 - (int)lround(c->crop[3] * p->ph);
	W = W < 1 ? 1 : W, H = H < 1 ? 1 : H;
	double most = wide > 0 && tall > 0 ? fmin(W / wide, H / tall) : 1;
	int by = most < 2 ? 1 : most > 64 ? 64 : (int)most, cw = W / by, ch = H / by;
	*w = p->pw, *h = p->ph;
	if ((!x0 && !y0 && W == p->pw && H == p->ph && !c->flip && by == 1) || ((W > p->pw || H > p->ph) && (size_t)cw * (size_t)ch > 1u << 26))
		return px;
	if (!p->cut || p->cw != cw || p->ch != ch || p->x0 != x0 || p->y0 != y0 || p->flip != c->flip || p->by != by) {
		free(p->cut);
		if (!(p->cut = malloc((size_t)cw * (size_t)ch * 4)))
			return px;
		p->cw = cw, p->ch = ch, p->x0 = x0, p->y0 = y0, p->flip = c->flip, p->by = by;
		for (int y = 0; y < ch; y++)
			for (int x = 0; x < cw; x++) {
				int u0 = x0 + (c->flip & 1 ? W - (x + 1) * by : x * by), v0 = y0 + (c->flip & 2 ? H - (y + 1) * by : y * by);
				uint32_t a = 0, r = 0, g = 0, b = 0;   /* (64 by 64 of 255 times 255: it all goes in) */
				for (int v = v0 < 0 ? 0 : v0; v < v0 + by && v < p->ph; v++)
					for (int u = u0 < 0 ? 0 : u0; u < u0 + by && u < p->pw; u++) {
						uint32_t k = px[(size_t)v * (size_t)p->pw + (size_t)u], ka = k >> 24;
						a += ka, r += (k >> 16 & 255) * ka, g += (k >> 8 & 255) * ka, b += (k & 255) * ka;
					}
				p->cut[(size_t)y * (size_t)cw + (size_t)x] = a ? a / (uint32_t)(by * by) << 24 | r / a << 16 | g / a << 8 | b / a : 0;
			}
	}
	*w = cw, *h = ch;
	return p->cut;
}

void pic_draw(Paper *p, const Chart *c, double x, double y, double w, double h)
{
	int iw, ih;
	double k = paper_on_screen(p) ? paper_scale(p) * draw_pct / 100 : 0;
	const uint32_t *px = shown(c, &iw, &ih, w * k, h * k);
	int turned = c->turn > 0.01;
	if (turned)
		paper_push(p, x, y, 1, c->turn, w, h), x = y = 0;
	if (px)
		paper_image(p, x, y, w, h, px, iw, ih);
	else {   /* (one we can't draw: where it is) */
		const double xy[] = {x, y, x + w, y, x + w, y + h, x, y + h};
		paper_lines(p, xy, 4, 1, 0.75, (RGB){0xa0, 0xa0, 0xa0});
	}
	if (turned)
		paper_pop(p);
}

/* ---------- put in ---------- */

static void over_add(Chart c, const char *what)   /* (on top, and chosen. What it has is the sheet's from here) */
{
	edit_begin(book, what);
	edit_charts(book, book->active);
	Chart *q = chart_add(cur());
	chart_free(q), *q = c;
	chart_on = cur()->nchart - 1;
	edit_end(book);
	win->focus = grid;
	refresh();
}

static void put_in(void *data, size_t n, const char *name, const char *what)   /* (data: malloc'd, ours from here) */
{
	Tab *t = cur();
	Chart c = {.pic = pic_new(data, n, name), .r = t->r, .c = t->c};
	int ax, ay, aw, ah;
	if (!edit_commit() || !pixels(c.pic)) {
		chart_free(&c);
		if (!ed.mode)
			ui_message(_("Deskpad Sheet"), _("That isn't a picture that can be put in a document. PNG and JPEG are."));
		return;
	}
	cells_area(ROWS - 1, COLS - 1, &ax, &ay, &aw, &ah);   /* (as large as it is, but no larger than most of what's in sight) */
	double k = fmin(1, fmin(fmax(aw * 80.0 / zoom, 100) / c.pic->w, fmax(ah * 80.0 / zoom, 100) / c.pic->h));
	c.w = (int)(c.pic->w * k + 0.5), c.h = (int)(c.pic->h * k + 0.5);
	c.w = c.w < 4 ? 4 : c.w, c.h = c.h < 4 ? 4 : c.h;
	over_add(c, what);
	in_sight(t->r, t->c);
}

static void picked(const char *path)
{
	FILE *f = path && *path ? fopen(path, "re") : NULL;
	Text t = {0};
	char b[16384];
	size_t n;
	if (!path || !*path)
		return;
	while (f && (n = fread(b, 1, sizeof b, f)) > 0 && t.n < 256u << 20)
		text_add(&t, b, n);
	if (f)
		fclose(f);
	if (!t.p)
		text_add(&t, "", 0);
	put_in(t.p, t.n, path, _("Insert Picture"));
}

void picture_insert(const char *dir)
{
	static const char *const exts[] = {".png", ".jpg", ".jpeg", ".gif", NULL};
	if (edit_commit())
		file_browse(win, dir, exts, "image-x-generic", picked);
}

/* ---------- copied and pasted ---------- */

static Chart kept;            /* (the last copied, while it's what's on the clipboard) */
static int has_kept;

void over_forget(void)
{
	if (has_kept)
		chart_free(&kept), has_kept = 0;
}

static void to_clip(const Chart *c)   /* (for this program's other windows as its file is, for others a PNG) */
{
	int w, h;
	const uint32_t *px = c->pic ? shown(c, &w, &h, 0, 0) : NULL;
	uint8_t *rgba = NULL, *out = NULL;
	if (px && px == c->pic->px && !strcmp(c->pic->kind, "png"))
		clip_set_png(c->pic->data, c->pic->n);
	else if (px && (rgba = malloc((size_t)w * (size_t)h * 4))) {
		png_image im = {.version = PNG_IMAGE_VERSION, .width = (unsigned)w, .height = (unsigned)h, .format = PNG_FORMAT_RGBA};
		png_alloc_size_t n = PNG_IMAGE_PNG_SIZE_MAX(im);   /* (more than it can come to: only what it does is ever touched) */
		for (size_t i = 0; i < (size_t)w * (size_t)h; i++)
			rgba[4 * i] = (uint8_t)(px[i] >> 16), rgba[4 * i + 1] = (uint8_t)(px[i] >> 8), rgba[4 * i + 2] = (uint8_t)px[i], rgba[4 * i + 3] = (uint8_t)(px[i] >> 24);
		int ok = (out = malloc(n)) && png_image_write_to_memory(&im, out, &n, 0, rgba, 0, NULL);
		clip_set_png(ok ? out : c->pic->data, ok ? n : c->pic->n);
	} else
		clip_set_text("");
	if (c->pic) {
		Text t = {0};
		text_add(&t, mark, MARK_N), text_add(&t, (const char *)c->pic->data, c->pic->n);
		clip_add_own(OWN, t.p, t.n), free(t.p);
	}
	free(rgba), free(out);
}

int over_copy(int cut)   /* (0: none's chosen) */
{
	Tab *t = cur();
	if (chart_on < 0 || chart_on >= t->nchart)
		return 0;
	over_forget(), ants_off();
	kept = chart_copy(&t->chart[chart_on]), has_kept = 1;
	to_clip(&kept);
	if (cut)
		over_drop(_("Cut"));
	refresh();
	return 1;
}

static void got_png(const char *d, size_t n)
{
	Text t = {0};
	if (!d || !n)
		return;
	text_add(&t, d, n);
	put_in(t.p, t.n, "", _("Paste"));
}
static void got_own(const char *d, size_t n) { d && n > MARK_N && !memcmp(d, mark, MARK_N) ? got_png(d + MARK_N, n - MARK_N) : paste_others(); }
void picture_paste(void) { (void)clip_paste_png(got_png); }
void over_paste(void)
{
	if (has_kept && clip_is_mine()) {
		Chart c = chart_copy(&kept);
		c.r = cur()->r, c.c = cur()->c, c.x = c.y = 0;
		over_add(c, _("Paste"));
	} else if (clip_paste_own(OWN, got_own) != 0)
		paste_others();
}
