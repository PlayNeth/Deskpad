/* What the parts that read a .docx share: docx.c has its text, docxstyle.c its styles and lists, docxdraw.c what's drawn. */
#ifndef WRITE_DOCXIN_H
#define WRITE_DOCXIN_H
#include "../show/art.h"
#include "lay.h"
#include "kept.h"

/* the parts of a table that its style can give looks of their own: each over those before it */
enum { P_ALL, P_VBAND1, P_VBAND2, P_BAND1, P_BAND2, P_LAST_COL, P_FIRST_COL, P_LAST_ROW, P_FIRST_ROW, PARTS };
typedef struct { Ops ops; uint32_t fill; } Part;   /* (P_ALL's ops are the style's) */
typedef struct { char id[64], name[64], base[64]; int kind; Ops ops; Part part[PARTS]; int bands[2]; int line; uint32_t color; int mine; } WStyle;   /* (kind: p, c, t; bands: how many rows, columns in one; mine: the document's, -1) */
typedef struct { char id[64], to[LINK_MOST], kind[200]; int out; } Rel;
typedef struct { ListLevel lv[9]; int nlv, id; char style[9][64]; } Abstract;
typedef struct { int id, abs, from[9], list; } Num;
typedef struct { Drawn *w; double x, y, gw, gh, wide; } GroupPart;   /* (wide: a part of the page's width) */
typedef struct {
	Zip z;
	Doc *d;
	WStyle *st; int nst;
	Rel *rel; int nrel;
	Abstract *ab; int nab;
	Num *num; int nnum;
	Ops defaults;
	Look base;                       /* (what they come to) */
	char major[48], minor[48];
	uint32_t theme[12];
	float lines[3];                  /* (how wide its three kinds of line are) */
	Art art;                         /* (whose colours and pictures shapes have) */
	GroupPart *part; int npart;      /* (what was in groups: where in them) */
	int deep, inner, root;           /* (how many shapes what's being read is in, how many tables in cells; which of the texts it's all in) */
	struct { char id[32]; int note; } *ref; int nref;   /* (a note's number, met in the text: which one it is there) */
	int noting;                      /* (the note that's being read, + 1) */
	Names names;                     /* (the prefixes there are, where it's reading) */
	char head[2][64], other[4][64];  /* (the header's and footer's relation; the first page's, and the even ones') */
} In;

/* ---- docx.c ---- */
int body_in(In *in, Xml *x, const char *name, int text, const char *until, int begun);

/* ---- docxstyle.c ---- */
int on_at(const Xml *x);   /* (<w:b/>, <w:b w:val="0"/>) */
int32_t num_at(const Xml *x, const char *k, int32_t none);
void setting_in(In *in, const Xml *x, const char *n, Ops *o);
WStyle *style_by(In *in, const char *id, int kind);
void style_on(In *in, const WStyle *s, Look *l, Set *set, int deep);
void parts_on(In *in, const WStyle *s, unsigned which, Look *l, Set *set);
uint32_t parts_fill(In *in, const WStyle *s, unsigned which);
void rels_in(In *in, const char *name);
const Rel *rel_by(const In *in, const char *id);
void theme_in(In *in);
uint32_t shade_at(const Xml *x);
int border_at(const Xml *x, uint32_t *c);   /* (its width, eighths of a point; 0: none) */
void styles_in(In *in);
void numbering_in(In *in);
void styles_mine(In *in);

/* ---- docxdraw.c ---- */
uint32_t theme_color(void *arg, const char *n, uint32_t ph);
int picture_by(void *in, const char *id);
void past_it(Xml *x);   /* (what x has come to: to its end) */
const char *rel_to(void *arg, const char *id, const char **kind, int *out);
int words_in(void *arg, Xml *x);
void drawing_in(In *in, const Node *dr, Para *p, const Look *now);
void vml_in(In *in, const Node *pict, Para *p, const Look *now, int kept);   /* (kept: the object it's the picture of) */

#endif
