/* A PDF's pages as Poppler draws them. Its library is found when it's wanted, so Folio opens everything else without it. All of this is the
 * worker's, but pop_have. */
#include "source.h"

#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>

typedef struct { double x1, y1, x2, y2; } PRect;
static struct {
	int tried;
	void *(*bytes_new)(const void *, size_t, void (*)(void *), void *);
	void (*bytes_unref)(void *), (*unref)(void *), (*gfree)(void *);
	void *(*open)(void *, const char *, void *);
	void *(*page)(void *, int);
	void (*render)(void *, void *);
	char *(*text)(void *);
	int (*layout)(void *, PRect **, unsigned *);
	void *(*surface)(unsigned char *, int, int, int, int);
	void *(*create)(void *);
	void (*scale)(void *, double, double), (*translate)(void *, double, double), (*destroy)(void *), (*surface_destroy)(void *), (*flush)(void *);
	void (*rgb)(void *, double, double, double), (*paint)(void *);
} l;
static void *doc;

int pop_have(void)
{
	if (!l.tried) {
		l.tried = -1;
		void *h = dlopen("libpoppler-glib.so.8", RTLD_NOW | RTLD_LOCAL);
		void *c = h ? dlopen("libcairo.so.2", RTLD_NOW | RTLD_LOCAL) : NULL, *g = h ? dlopen("libglib-2.0.so.0", RTLD_NOW | RTLD_LOCAL) : NULL, *o = h ? dlopen("libgobject-2.0.so.0", RTLD_NOW | RTLD_LOCAL) : NULL;
		int ok = h && c && g && o;
#define SYM(f, from, name) ok = ok && (*(void **)&l.f = dlsym(from, name)) != NULL
		SYM(bytes_new, g, "g_bytes_new_with_free_func"), SYM(bytes_unref, g, "g_bytes_unref"), SYM(gfree, g, "g_free"), SYM(unref, o, "g_object_unref");
		SYM(open, h, "poppler_document_new_from_bytes"), SYM(page, h, "poppler_document_get_page"), SYM(render, h, "poppler_page_render");
		SYM(text, h, "poppler_page_get_text"), SYM(layout, h, "poppler_page_get_text_layout");
		SYM(surface, c, "cairo_image_surface_create_for_data"), SYM(create, c, "cairo_create"), SYM(scale, c, "cairo_scale"), SYM(translate, c, "cairo_translate"), SYM(destroy, c, "cairo_destroy");
		SYM(surface_destroy, c, "cairo_surface_destroy"), SYM(flush, c, "cairo_surface_flush"), SYM(rgb, c, "cairo_set_source_rgb"), SYM(paint, c, "cairo_paint");
#undef SYM
		if (ok)
			l.tried = 1;
	}
	return l.tried > 0;
}

void pop_close(void)
{
	if (doc)
		l.unref(doc);
	doc = NULL;
}

void pop_load(uint8_t *d, size_t n, const char *password)
{
	pop_close();
	if (!pop_have()) {
		free(d);
		return;
	}
	void *b = l.bytes_new(d, n, free, d);
	doc = l.open(b, password && *password ? password : NULL, NULL);
	l.bytes_unref(b);
}

uint32_t *pop_render(int page, double scale, int x, int y, int w, int h)
{
	void *g = doc ? l.page(doc, page) : NULL;
	uint32_t *px = g ? malloc((size_t)w * (size_t)h * 4) : NULL;
	if (px) {
		memset(px, 0xff, (size_t)w * (size_t)h * 4);
		void *s = l.surface((unsigned char *)px, 0, w, h, w * 4), *c = l.create(s);
		l.translate(c, -x, -y), l.scale(c, scale, scale);
		l.render(g, c);
		l.destroy(c), l.flush(s), l.surface_destroy(s);
	}
	if (g)
		l.unref(g);
	return px;
}

PageText *pop_text(int page)
{
	void *g = doc ? l.page(doc, page) : NULL;
	PageText *t = calloc(1, sizeof *t);
	if (!t)
		abort();
	char *s = g ? l.text(g) : NULL;
	PRect *r = NULL;
	unsigned n = 0;
	if (s && l.layout(g, &r, &n)) {
		t->t = strdup(s), t->g = malloc((n + 1) * sizeof *t->g);
		const char *c = t->t;
		for (unsigned i = 0; t->g && t->t && i < n && *c; i++) {
			t->g[t->n++] = (Letter){(int)(c - t->t), (float)r[i].x1, (float)r[i].y1, (float)(r[i].x2 - r[i].x1), (float)(r[i].y2 - r[i].y1)};
			for (c++; ((unsigned char)*c & 0xc0) == 0x80; c++)
				;
		}
		if (t->t)
			t->t[c - t->t] = 0;
	}
	if (!t->t)
		t->t = strdup("");
	if (l.gfree)
		l.gfree(s), l.gfree(r);
	if (g)
		l.unref(g);
	return t;
}
