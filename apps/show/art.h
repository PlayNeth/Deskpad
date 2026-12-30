/* Shapes, on paper and in files: what Show's slides and Write's documents have in common. How they're painted (paint.c), XML as
 * a tree (node.c), and how Office's files have them (art.c: DrawingML) and OpenDocument's (odg.c). */
#ifndef SHOW_ART_H
#define SHOW_ART_H
#include "../../common/xml.h"
#include "../../common/zip.h"
#include "../write/files.h"
#include "deck.h"

/* ---- paint.c ---- */
Paint paint_solid(uint32_t c);
RGB rgb_of(uint32_t c);
void paint_rect(Paper *p, Doc *d, const Paint *f, double x, double y, double w, double h);
void shape_paint(Paper *p, Doc *d, const Shape *s);      /* (all but its text, at 0, 0; d: whose pictures) */
void pictures_forget(void);                              /* (those made to be drawn: a document's go with it) */

/* ---- node.c: an XML file as a tree, whose parts are looked for here and there in it ---- */
typedef struct Node Node;
struct Node {
	char *name;                           /* (without its prefix; NULL: text) */
	char *text;                           /* (a text's) */
	struct { char *k, *v; } *at; int nat; /* (without their prefixes, but r:id and the like: "r:id") */
	int took;                             /* (what `take` made of it) */
	Node *kid, *last, *next, *up;
};
Node *tree_read(const Zip *z, const char *part);          /* (NULL: there's none) */
/* what's in the element x has just come to, up to its end, x past it. take: asked at each that begins in it; one it reads itself, to
   its end, it says so with a number other than 0 */
Node *tree_from(Xml *x, int (*take)(void *arg, Xml *x), void *arg);
extern int tree_broken;                                  /* (something of a file couldn't be read) */
void tree_free(Node *n);
Node *kid(const Node *n, const char *name);              /* (the first such, or NULL; n may be) */
Node *kid_at(const Node *n, const char *path);           /* ("spPr/xfrm/off") */
const char *at(const Node *n, const char *k);            /* (NULL: not there) */
double at_num(const Node *n, const char *k, double other);
int is(const Node *n, const char *name);
const char *tree_type(const Node *types, const char *part);   /* (what [Content_Types].xml, read, says a part is) */

/* ---- art.c ---- */
#define EMU 12700.0                       /* (a point, as Office's drawings count) */
typedef struct {                          /* (whose: what a theme's colour is, by its name; a picture's number, by its relation) */
	void *arg;
	uint32_t (*named)(void *arg, const char *name, uint32_t ph);
	int (*picture)(void *arg, const char *id);
} Art;
uint32_t color_light(uint32_t c, double k, int up);
int art_color_of(const Art *in, const Node *holder, uint32_t ph, uint32_t *c, int *clear);   /* (the colour in it; ph: what phClr is) */
int art_fill(const Art *in, const Node *holder, uint32_t ph, Paint *f, const Paint *group);   /* (1: it says) */
void art_line(const Art *in, const Node *ln, uint32_t ph, Shape *s);
void art_outline(const Node *pr, Shape *s);              /* (prstGeom or custGeom; its size is known) */
void art_box(const Node *b, Shape *s);                   /* (a bodyPr) */
void art_place(const Node *x, Shape *s);                 /* (an xfrm) */
typedef struct Group { double ox, oy, cx, cy, sx, sy, w, h, turn; int flipx, flipy; const struct Group *up; Paint fill; uint32_t link; } Group;
Group art_group(const Art *in, const Node *pr, const Group *up);   /* (a grpSpPr) */
void art_group_on(const Group *g, Shape *s);             /* (where it is, out of the groups it's in) */
void art_color_out(ZipOut *z, uint32_t c, int clear);
void art_fill_out(ZipOut *z, const Paint *f, const char *pic);   /* (pic: its picture's relation) */
void art_outline_out(ZipOut *z, const Shape *s);
void art_line_out(ZipOut *z, const Shape *s);

/* ---- odg.c ---- */
typedef struct {                          /* (whose: a style by its family and name; a picture's number, by its address) */
	void *arg;
	const Node *(*style)(void *arg, const char *family, const char *name);
	int (*picture)(void *arg, const char *href);
} Odf;
typedef struct { const char *fill, *color, *shade, *image, *clear, *stroke, *line, *width, *dash, *m0, *m1; int shadow; } Graphic;   /* (as the styles have it, till the last has said) */
double odf_len(const char *v, double other);             /* (points) */
double odf_lena(const Node *n, const char *k, double other);
void odf_graphic(const Node *g, Graphic *w, Shape *s);   /* (a style's graphic-properties; s NULL: only what's painted) */
Paint odf_paint(const Odf *in, const Graphic *w, Paint other);
void odf_line(const Odf *in, const Graphic *w, Shape *s);
void odf_place(const Node *n, Shape *s);
void odf_shape(const Node *n, Shape *s);                 /* (its outline: odf_place has been there) */
void buf_esc(Buf *b, const char *s, size_t n);
/* drawn: the styles its fill needs, for everyone's; shades: how many there are so far; pics: its pictures' names up to their numbers */
void odf_fill_out(Buf *b, Buf *drawn, int *shades, const Paint *f, const Doc *d, const char *pics);
void odf_place_out(Buf *b, const Shape *s);
void odf_line_out(Buf *b, const Shape *s);
void odf_box_out(Buf *b, const Shape *s);
void odf_adjusted_out(Buf *b, const Shape *s);
void odf_outline_out(Buf *b, const Shape *s);
extern const char odf_tips[];
#endif
