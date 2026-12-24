/* Pictures over the cells, as files keep them: each kept as it came, whether it can be drawn or not. */
#include "../works/metafile.h"
#include "files.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t be(const uint8_t *p, int n)
{
	uint32_t v = 0;
	while (n--)
		v = v << 8 | *p++;
	return v;
}

/* its kind and its size, from its bytes: how many of its dots are an inch, when it says, makes them pixels */
static void know(Pic *p)
{
	const uint8_t *d = p->data;
	size_t n = p->n;
	double w = 0, h = 0, across = 96, down = 96;   /* (dots to an inch) */
	const char *kind = NULL;
	if (n > 24 && !memcmp(d, "\x89PNG\r\n\x1a\n", 8)) {
		kind = "png", w = be(d + 16, 4), h = be(d + 20, 4);
		for (size_t i = 8; i + 21 <= n && memcmp(d + i + 4, "IDAT", 4); i += 12 + (size_t)be(d + i, 4))
			if (!memcmp(d + i + 4, "pHYs", 4) && d[i + 16] == 1)
				across = be(d + i + 8, 4) * 0.0254, down = be(d + i + 12, 4) * 0.0254;
	} else if (n > 4 && d[0] == 0xff && d[1] == 0xd8) {
		kind = "jpeg";
		for (size_t i = 2; i + 18 < n && d[i] == 0xff;) {
			int m = d[i + 1];
			if (m == 0xff) {
				i++;
				continue;
			}
			if (m == 0xe0 && !memcmp(d + i + 4, "JFIF", 5) && d[i + 11]) {
				double k = d[i + 11] == 2 ? 2.54 : 1;
				across = be(d + i + 12, 2) * k, down = be(d + i + 14, 2) * k;
			} else if (m >= 0xc0 && m <= 0xcf && m != 0xc4 && m != 0xc8 && m != 0xcc) {
				h = be(d + i + 5, 2), w = be(d + i + 7, 2);
				break;
			}
			i += 2 + (size_t)be(d + i + 2, 2);
		}
	} else if (n > 10 && !memcmp(d, "GIF8", 4))
		kind = "gif", w = d[6] | d[7] << 8, h = d[8] | d[9] << 8;
	else if (n > 26 && !memcmp(d, "BM", 2)) {
		uint32_t up = d[22] | d[23] << 8 | d[24] << 16 | (uint32_t)d[25] << 24;   /* (less than 0: from the top down) */
		kind = "bmp", w = d[18] | d[19] << 8, h = up >> 31 ? -up : up;
	} else if ((kind = metafile_kind(d, n))) {
		int mw, mh;
		if (metafile_size(d, n, &mw, &mh) == 0)
			w = mw, h = mh;
	}
	if (kind)
		snprintf(p->kind, sizeof p->kind, "%s", kind);
	int odd = !(across >= 20 && across <= 5000 && down >= 20 && down <= 5000);   /* (it can't mean that) */
	w *= odd ? 1 : 96 / across, h *= odd ? 1 : 96 / down;
	p->w = (int)fmin(w + 0.5, 1e6), p->h = (int)fmin(h + 0.5, 1e6);
	if (p->w < 1 || p->h < 1)
		p->w = p->h = 0;
}

Pic *pic_new(void *data, size_t n, const char *name)
{
	Pic *p = calloc(1, sizeof *p);
	const char *e = strrchr(name, '.');
	int k = 0;
	if (!p)
		abort();
	p->data = data, p->n = n, p->uses = 1;
	while (e && isalnum((unsigned char)*++e) && k < 7)
		p->kind[k++] = (char)tolower((unsigned char)*e);
	if (!k)
		strcpy(p->kind, "bin");
	know(p);
	return p;
}

Pic *pic_in(const Book *b, const Zip *z, const char *part)
{
	ZipIn f;
	Text t = {0};
	char q[16384];
	size_t k;
	for (int s = 0; s < b->nslot; s++)
		for (int i = 0; b->tab[s] && i < b->tab[s]->nchart; i++) {
			Pic *p = b->tab[s]->chart[i].pic;
			if (p && !strcmp(p->from, part)) {
				p->uses++;
				return p;
			}
		}
	if (!*part || strlen(part) >= sizeof ((Pic *)0)->from || zip_entry(z, part, &f) != 0)
		return NULL;
	while ((k = zip_read(&f, q, sizeof q)) > 0 && t.n < 256u << 20)
		text_add(&t, q, k);
	zip_end(&f);
	if (!t.n) {
		free(t.p);
		return NULL;
	}
	Pic *p = pic_new(t.p, t.n, part);
	strcpy(p->from, part);
	return p;
}

const char *pic_type(const Pic *p)
{
	static const char *const t[][2] = {{"png", "image/png"}, {"jpeg", "image/jpeg"}, {"jpg", "image/jpeg"}, {"gif", "image/gif"}, {"bmp", "image/bmp"}, {"emf", "image/x-emf"}, {"wmf", "image/x-wmf"}, {"emz", "image/x-emz"}, {"wmz", "image/x-wmz"},
		{"svg", "image/svg+xml"}, {"tif", "image/tiff"}, {"tiff", "image/tiff"}, {"webp", "image/webp"}, {"pict", "image/pict"}, {"pct", "image/pict"}};
	for (size_t i = 0; i < sizeof t / sizeof *t; i++)
		if (!strcmp(p->kind, t[i][0]))
			return t[i][1];
	return "application/octet-stream";
}

int pic_at(const Pics *l, const Pic *p)
{
	int i = 0;
	while (i < l->n && l->v[i] != p)
		i++;
	return i;
}

Pics pics_of(const Book *b)
{
	Pics l = {0};
	for (int i = 0; i < b->ntab; i++) {
		const Tab *t = b->tab[b->order[i]];
		for (int k = 0; k < t->nchart; k++)
			if (t->chart[k].pic && pic_at(&l, t->chart[k].pic) == l.n) {
				if (!(l.v = realloc(l.v, (size_t)(l.n + 1) * sizeof *l.v)))
					abort();
				l.v[l.n++] = t->chart[k].pic;
			}
	}
	return l;
}

int aside(const Chart *c)
{
	double t = fmod(c->turn, 180);
	return t >= 45 && t < 135;
}

void settle(const Tab *t, Chart *c, double x, double y)
{
	c->r = c->r < 0 ? 0 : c->r >= ROWS ? ROWS - 1 : c->r, c->c = c->c < 0 ? 0 : c->c >= COLS ? COLS - 1 : c->c;
	for (; x > 0 && x >= px_across(t, c->c) && c->c < COLS - 1; c->c++)
		x -= px_across(t, c->c);
	for (; y > 0 && y >= px_down(t, c->r) && c->r < ROWS - 1; c->r++)
		y -= px_down(t, c->r);
	while (x < 0 && c->c > 0)
		x += px_across(t, --c->c);
	while (y < 0 && c->r > 0)
		y += px_down(t, --c->r);
	c->x = x < 0 ? 0 : (int)(fmin(x, 1e5) + 0.5), c->y = y < 0 ? 0 : (int)(fmin(y, 1e5) + 0.5);
}
