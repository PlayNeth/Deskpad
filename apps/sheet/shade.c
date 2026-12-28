/* A cell's fill that goes from one colour to another, on the screen and on paper (how it goes: grad_paint, looks.c). */
#include "sheet.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* on the screen each cell's is a picture the X server keeps: a sheet's cells are mostly of a few sizes and a few fills, so as it's
 * scrolled they're only laid down again */
typedef struct { uint32_t id, over; int w, h, mirror; Picture pic; } Tile;
enum { TILES = 4096, PIXELS = 6 << 20, LARGE = 1 << 20 };   /* (so many, and so many pixels altogether; one that's larger is drawn anew, as far as it's in sight) */
static Tile tile[TILES * 2];
static int ntile, npixels;

static Picture picture(const uint32_t *px, int w, int h)
{
	Display *d = ui_display();
	Pixmap pm = XCreatePixmap(d, DefaultRootWindow(d), (unsigned)w, (unsigned)h, 32);
	GC gc = XCreateGC(d, pm, 0, NULL);
	XImage *im = XCreateImage(d, NULL, 32, ZPixmap, 0, (char *)px, (unsigned)w, (unsigned)h, 32, w * 4);
	if (im) {
		uint16_t probe = 1;
		im->byte_order = *(unsigned char *)&probe ? LSBFirst : MSBFirst;
		XPutImage(d, pm, gc, im, 0, 0, 0, 0, (unsigned)w, (unsigned)h);
		im->data = NULL;
		XDestroyImage(im);
	}
	Picture p = XRenderCreatePicture(d, pm, XRenderFindStandardFormat(d, PictStandardARGB32), 0, NULL);
	XFreePixmap(d, pm), XFreeGC(d, gc);   /* (the picture has it) */
	return p;
}

/* w x h of one that's bw x bh in all, from x, y of it on, in the screen's pixels. mirror: it'll be turned over, right to left */
static Picture painted(const Grad *g, int bw, int bh, int x, int y, int w, int h, uint32_t over, int mirror)
{
	uint32_t *px = malloc((size_t)w * (size_t)h * 4);
	if (!px)
		return None;
	grad_paint(g, bw, bh, mirror ? bw - x - w : x, y, w, h, px);
	for (size_t i = 0, n = (size_t)w * (size_t)h; over != 0xffffff && i < n; i++)
		px[i] = 0xff000000u | (px[i] >> 16 & 255) * (over >> 16) / 255 << 16 | (px[i] >> 8 & 255) * (over >> 8 & 255) / 255 << 8 | (px[i] & 255) * (over & 255) / 255;
	for (int j = 0; mirror && j < h; j++)
		for (uint32_t *a = px + (size_t)j * (size_t)w, *z = a + w - 1; a < z; a++, z--) {
			uint32_t was = *a;
			*a = *z, *z = was;
		}
	Picture p = picture(px, w, h);
	free(px);
	return p;
}

static Picture kept(const Grad *g, int w, int h, uint32_t over, int mirror)
{
	uint32_t i = (g->id * 2654435761u ^ (uint32_t)w * 40503u ^ (uint32_t)h * 1000003u ^ over ^ (uint32_t)mirror) * 2654435761u >> 19;   /* (TILES * 2 of them) */
	for (; tile[i].pic; i = (i + 1) & (TILES * 2 - 1))
		if (tile[i].id == g->id && tile[i].w == w && tile[i].h == h && tile[i].over == over && tile[i].mirror == mirror)
			return tile[i].pic;
	if (ntile == TILES || npixels + w * h > PIXELS) {   /* (full: from the beginning) */
		for (int k = 0; k < TILES * 2; k++)
			if (tile[k].pic)
				XRenderFreePicture(ui_display(), tile[k].pic);
		memset(tile, 0, sizeof tile), ntile = npixels = 0;
		return kept(g, w, h, over, mirror);
	}
	Picture p = painted(g, w, h, 0, 0, w, h, over, mirror);
	if (p)
		tile[i] = (Tile){g->id, over, w, h, mirror, p}, ntile++, npixels += w * h;
	return p;
}

void shade_draw(Surface *s, const Grad *g, int bx, int by, int bw, int bh, int x, int y, int w, int h, RGB over)
{
	int px = dpX(bx), py = dpY(by), pw = dpw(bx, bw), ph = dpw(by, bh), x0 = dpX(x), y0 = dpY(y), x1 = x0 + dpw(x, w), y1 = y0 + dpw(y, h);
	uint32_t o = (uint32_t)(over.r << 16 | over.g << 8 | over.b);
	x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0, x1 = x1 > s->w ? s->w : x1, y1 = y1 > s->h ? s->h : y1;
	if (x1 <= x0 || y1 <= y0 || pw < 1 || ph < 1)
		return;
	int large = (long)pw * ph > LARGE;
	Picture p = large ? painted(g, pw, ph, x0 - px, y0 - py, x1 - x0, y1 - y0, o, s->mirror) : kept(g, pw, ph, o, s->mirror);
	if (!p)
		return;
	XRenderComposite(ui_display(), PictOpSrc, p, None, s->pic, large ? 0 : x0 - px, large ? 0 : y0 - py, 0, 0, x0, y0, (unsigned)(x1 - x0), (unsigned)(y1 - y0));
	if (large)
		XRenderFreePicture(ui_display(), p);
}

void shade_paper(Paper *p, const Grad *g, double bx, double by, double bw, double bh, double x, double y, double w, double h)
{
	double k = paper_on_screen(p) ? paper_scale(p) * draw_pct / 100 : 2;   /* (its pixels, to a point: twice the screen's in a PDF) */
	k = fmin(k, sqrt(4e6 / fmax(w * h, 1)));
	int across = !g->path && fabs(remainder(g->turn, 180)) < 1e-9, down = !g->path && fabs(remainder(g->turn - 90, 180)) < 1e-9;
	int iw = down ? 1 : (int)fmax(ceil(w * k), 1), ih = across ? 1 : (int)fmax(ceil(h * k), 1);
	if (w <= 0 || h <= 0 || bw <= 0 || bh <= 0)
		return;
	uint32_t *px = malloc((size_t)iw * (size_t)ih * 4);
	if (!px)
		return;
	double sx = iw / w, sy = ih / h;
	grad_paint(g, bw * sx, bh * sy, (int)lrint((x - bx) * sx), (int)lrint((y - by) * sy), iw, ih, px);
	paper_image(p, x, y, w, h, px, iw, ih);
	free(px);
}
