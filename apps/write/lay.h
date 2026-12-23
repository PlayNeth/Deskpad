/* The document on its pages: where each line is, and which place in the text is where. Points, from each page's corner. */
#ifndef WRITE_LAY_H
#define WRITE_LAY_H
#include "../works/paper.h"
#include "text.h"

/* a paragraph in lines: kept with it (Para.laid) until it changes or its width does */
enum { P_TEXT, P_SPACE, P_TAB, P_OBJECT };
typedef struct { int from, to; float x, w; uint16_t look; uint8_t kind, level, dots; } Piece;   /* (as they're seen, left to right; level odd: right to left) */
typedef struct { int from, to, piece, npiece; float asc, h, w; } Line;    /* (asc: its baseline from its top; w: to its text's end) */
typedef struct {
	float width, height;
	int nline, npiece, page, pages, names;   /* (page, pages, names: what its fields say) */
	char label[32];
	float label_x, label_w;
	int rtl, fields;
	Line *line;
	Piece *piece;
} Laid;

typedef struct { int p, line, page, copy; float x, y; } Spot;        /* (a line of the body: x, y its corner; copy: a table's first row, on a later page) */
typedef struct { int table, r, c, page, first, last; float x, y, w, h; } Box;   /* (a cell's part on a page; first, last: it begins, ends there) */
typedef struct {
	Spot *spot; int nspot, cspot;
	Box *box; int nbox, cbox;
	int *first; int cfirst;          /* (each paragraph's first spot) */
	int pages, edits;
} Layout;
extern Layout lay;

void lay_out(Doc *d);                    /* (what's changed, and what comes after it) */
void lay_free(void);
void lay_fields(const char *file, const char *title);
Laid *lay_para(Doc *d, int text, int p, float width, int page);
/* (a paragraph that's in no document's text: a slide's. label: its number or bullet, from label_next, which counts from
   label_begin) */
Laid *lay_alone(Doc *d, Para *p, float width, int page, const char *label);
void label_begin(void);
void label_next(const Doc *d, const Set *s, char *out, size_t n);
float lay_gap(const Doc *d, const Para *a, const Para *b);           /* (the room between two) */
float lay_width(const Doc *d, int text, int p);                      /* (how wide its column is) */
float lay_margin(const Doc *d, int text, float *width, float *height);   /* (a header's or footer's top, and how tall it is) */
/* in one line: how far along a place is, and the place at so far along */
float line_x(const Doc *d, const Para *p, const Laid *l, int line, int at);
int line_at(const Doc *d, const Para *p, const Laid *l, int line, float x);
int line_of(const Laid *l, int at, int end);   /* (end: at the end of one, rather than the next's start, when it's both) */
int spot_of(int p, int line);
void look_face(const Look *l, Face **f, double *size, double *rise);
float look_width(const Look *l, const char *s, int n);
int look_text(const Look *l, const char *s, int n, char *out, size_t max);   /* (capitals, when that's how it's seen) */
int field_text(const Doc *d, int kind, int page, char *out, size_t n);
void list_label(const Doc *d, const Set *s, const int *count, char *out, size_t n);
void lay_draw(Paper *pp, Doc *d, int page, int only);   /* (only: -1 all; a text: the others paler) */
void lay_line_draw(Paper *pp, Doc *d, const Para *p, const Laid *l, int line, float x, float y, int page, float pale);
#endif
