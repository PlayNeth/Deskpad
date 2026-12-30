/* What the parts that lay documents out share, lay.h being what the rest of the program sees. lay.c: pages, from the body, its
 * tables, its notes and its shapes; layline.c: a paragraph in lines; layblock.c: a text by itself (a cell's, a shape's, a
 * note's); laydraw.c: all of it drawn. */
#ifndef WRITE_LAYIN_H
#define WRITE_LAYIN_H
#include "../show/art.h"
#include "lay.h"
#include "kept.h"
#include "util.h"

enum { RULE = 10, BETWEEN = 2 };         /* (the room the notes' line takes, and that between two) */

/* the shapes in the paragraph being laid that are in its lines, and how big each is: found before it's begun, for what's written in
 * them is laid out too */
typedef struct { int drawn; float w, h; } Sized;

/* where text doesn't go on a page: a shape that it goes round, with the room about it. p: the paragraph it's with (-1: a header's) */
typedef struct { int p, page; float x0, y0, x1, y1; uint8_t side, full, kind, below; } Zone;   /* (full: nothing beside it; kind: which pages have it (kind_of), when it's a header's;
   below: it's never in the way of what's before its paragraph) */

typedef struct { float top, foot; } BodyAt;

/* a paragraph that goes round something: from where on its page its lines are, h about how tall each is */
typedef struct { int on, page; float x, y, h; } Flow;

/* where what's written in it goes: from its corner; tall: how tall it is */
typedef struct { float x, y, w, tall, h; } Within;   /* (h: the shape's, that may be as tall as what's in it) */

/* ---- lay.c ---- */
extern int lay_names;   /* (goes up when they change) */
float text_w(const Doc *d);
float foot_of(int page);   /* (above the notes there) */

/* ---- layline.c ---- */
int is_small(const Look *l, const char *s, int n);   /* (small capitals: the ones that were small letters) */
int said(const Doc *d, const Look *l, int page, char *out, size_t n);
extern const Sized *sized;
extern int nsized;
extern int lay_writing;   /* (what's being laid is what's written in a shape: how deep) */
extern Zone *zone;
extern int nzone, czone;
extern BodyAt body_of[3];   /* (a page's body, within what its header and footer take: with the usual ones, the first page's, the even ones') */
extern int first_own, even_own;   /* (there are such) */
int kind_of(int page);
float top_of(int page);
float foot_all(int page);
int in_way(const Zone *z, int page, float y, float h);
extern Flow lay_flow;   /* (for the next one that's laid) */
Laid *para_lay(const Doc *d, const Para *p, float width, int page, const char *label);

/* ---- layblock.c ---- */
int floats(const Para *p, const Drawn *w);   /* (it has a place of its own, out of the line) */
float table_x(const Table *t, float room);
void rows_lay(Doc *d, Text *b, const Table *t, int from, int end, int page, int *at, float *need);
float cell_down(const Doc *d, const Text *b, int a, int z, int valign, float h);
void spot_add(Places *o, Spot s);
void box_add(Places *o, Box b);
void places_free(Places *o);
float block(Doc *d, int text, float w, int page, Places *o);
Within within(Doc *d, int drawn, int page);
float drawn_wide(const Doc *d, int drawn);
Laid *laid(Doc *d, Para *p, float width, int page, const char *label);

#endif
