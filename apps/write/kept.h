/* What a Word file has that isn't ours to change: charts, diagrams, equations, another program's objects. Each is shown, and goes
 * back into a Word file as it came: its XML, and the parts of the file it leads to. */
#ifndef WRITE_KEPT_H
#define WRITE_KEPT_H
#include "../show/art.h"

enum { KEPT_SUM, KEPT_CHART, KEPT_DIAGRAM, KEPT_OBJECT, KEPT_OTHER };
typedef struct { char *id, *kind, *to; int part; } KeptLink;    /* (a relation: its name, its type, and which part it's to; -1: out of the file, to `to`) */
typedef struct { char ext[12]; char *type; uint8_t *data; size_t n; KeptLink *link; int nlink; size_t at, len; int own; } KeptPart;   /* (own: one of the element's own relations is named in it, from at on, len letters long: which + 1) */
typedef struct { Shape s; char *t; float size; uint32_t c; double x, y, w, h; } KeptShape;   /* (a diagram's, and what's written in it) */
struct Kept {
	int ref, what;
	Buf xml;                         /* (each name of a relation in it is KEPT_MARK and its number, three digits) */
	KeptLink *link; int nlink;
	KeptPart *part; int npart;
	char *say;                       /* (an equation, in a line) */
	Plot *plot;
	KeptShape *s; int ns;
	double w, h;                     /* (as it came: points) */
	char font[48];
};
#define KEPT_MARK '\1'

/* the names (xmlns) there are where one is, and those that who doesn't know them is to pass over */
typedef struct { struct { char pre[24], *uri; } *ns; int n; char pass[400]; } Names;
void names_seen(Names *n, const Xml *x);         /* (at every element, before what's in it) */
void names_free(Names *n);

Kept *kept_new(int what);
void kept_drop(Kept *k);                         /* (one that has it less) */
int kept_put(Doc *d, Kept *k);                   /* (it's the document's now: its number + 1; 0: there's no room, and it's gone) */
int kept_xml(Kept *k, Xml *x, const Names *in);  /* (the element x has come to, x past it. 0 ok; -1: it can't be kept, though what's in it can be read) */
/* a relation of the part it's in: its type, where it leads, and whether that's out of the file; NULL: there's none */
typedef const char *(*KeptRel)(void *arg, const char *id, const char **kind, int *out);
int kept_parts(Kept *k, const Zip *z, KeptRel rel, void *arg);   /* (what its relations lead to. 0 ok) */
const KeptPart *kept_part(const Kept *k, const char *kind);      /* (the first that one of its own relations of that type, by its end, leads to) */
Node *kept_tree(const void *xml, size_t n, int (*take)(void *arg, Xml *x), void *arg);
char *sum_said(const Node *n);                   /* (an equation, in a line. free's) */
void kept_draw(Paper *p, Doc *d, const Kept *k, double w, double h);
int kept_here(const Doc *d, int text, uint8_t *used);   /* (those in that text, and in its shapes, marked; how many) */
int kept_in(const Doc *d, int text, uint8_t *used);     /* (and in its notes) */
unsigned kept_lost(const Doc *d);                /* (what of them a file of another kind can't have: LOST_SHAPES, LOST_OBJECTS) */
/* into a file: number: which of the document's it is, + 1 */
void kept_out(ZipOut *z, const Doc *d, int number);                      /* (the element) */
void kept_types_out(ZipOut *z, const Doc *d, const uint8_t *used);       /* (what kind its parts are) */
void kept_rels_out(ZipOut *z, const Doc *d, const uint8_t *used);        /* (the relations of the part it's in) */
void kept_parts_out(ZipOut *z, const Doc *d, const uint8_t *used);
#endif
