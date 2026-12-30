/* The document on its pages: where each line is, and which place in the text is where. Points, from each page's corner. */
#ifndef WRITE_LAY_H
#define WRITE_LAY_H
#include "../works/paper.h"
#include "text.h"

/* a paragraph in lines: kept with it (Para.laid) until it changes or its width does */
enum { P_TEXT, P_SPACE, P_TAB, P_OBJECT };
typedef struct { int from, to; float x, w; uint16_t look; uint8_t kind, level, dots; } Piece;   /* (as they're seen, left to right; level odd: right to left) */
/* (asc: its baseline from its top; w: to its text's end; and, in a paragraph that goes round something: skip: the room left above it;
   beside: the next is on the same row; turn: it begins a page) */
typedef struct { int from, to, piece, npiece; float asc, h, w, skip; uint8_t beside, turn; } Line;   /* (in one that's cut, each line's a part of its table: skip: from how far down it) */
typedef struct {
	float width, height;
	int nline, npiece, page, pages, names;   /* (page, pages, names: what its fields say) */
	char label[96];
	float label_x, label_w;
	int rtl, fields, drawn, round, cut;   /* (drawn: it has shapes in it; round: it goes round something, where it is now; cut: it's a table in a cell, in as many parts as it can be cut in between pages) */
	float sizes;                     /* (theirs, added up: when they change, so do its lines) */
	Line *line;
	Piece *piece;
} Laid;

typedef struct { int p, line, page, copy; float x, y; } Spot;        /* (a line of the body: x, y its corner; copy: a table's first row, on a later page) */
typedef struct { int table, r, c, page, first, last; float x, y, w, h; } Box;   /* (a cell's part on a page; first, last: it begins, ends there) */
typedef struct {                         /* (where a text's lines and cells are) */
	Spot *spot; int nspot, cspot;
	Box *box; int nbox, cbox;
	int *first; int cfirst;          /* (each paragraph's first spot) */
} Places;
/* a shape on its page: in which paragraph's text; floats: it has a place of its own; layer: 0 under the text, 1 in it, 2 over it. page -1:
   a header's or footer's, on every one. A table in a cell has one for each of its parts: from, to: what's in it of the table, down */
typedef struct { int drawn, text, p, at, page, floats, layer, order, z; float x, y, w, h, from, to; } Put;
/* a part of a note, on its page: what's from there to there of its text, as it is laid out by itself; y: on the page. foot: it's a
   footnote's (at the foot of the page; else it goes on after the text); first: the first there, under a line */
typedef struct { int text, page, foot, first; float from, to, y; } NotePart;
typedef struct {
	Places body;
	NotePart *note; int nnote, cnote;
	Put *put; int nput, cput;        /* (from the lowest to the topmost) */
	int pages, edits;
} Layout;
extern Layout lay;

void lay_out(Doc *d);                    /* (what's changed, and what comes after it) */
void lay_free(void);
void lay_fields(const char *file, const char *title);
/* (a paragraph that's in no document's text: a slide's. label: its number or bullet, from label_next, which counts from
   label_begin) */
Laid *lay_alone(Doc *d, Para *p, float width, int page, const char *label);
void label_begin(void);
void label_next(const Doc *d, const Set *s, char *out, size_t n);
float lay_gap(const Doc *d, const Para *a, const Para *b);           /* (the room between two) */
float lay_width(const Doc *d, int text, int p);                      /* (how wide its column is) */
float lay_margin(const Doc *d, int text, float *width, float *height);   /* (a header's or footer's top, and how tall it is; or of what's written in a shape) */
const Places *lay_at(Doc *d, int text, int page);                    /* (any of its texts, on its page; a header's or a footer's: on that one. Good until the next is asked for) */
float lay_left(const Doc *d, int text);                              /* (where their paragraphs begin, across) */
const Put *lay_put(const Doc *d, int text);                          /* (the shape that has that text, or NULL) */
int lay_under(const Doc *d, int text);                               /* (which of the page's own texts a shape's is with, however deep; themselves) */
float drawn_tall(Doc *d, int drawn);                                  /* (a shape: as tall as what's in it, when it grows) */
int note_under(const Doc *d, int page, float y);                       /* (the text of the note that's there; 0) */
int page_of_note(int text);                                               /* (where it begins; -1: it isn't on any) */
int margin_first(int text);                                            /* (the first page that has that header or footer; -1: none has) */
int put_on(const Doc *d, const Put *p, int page);                    /* (it's on that page) */
/* in one line: how far along a place is, and the place at so far along */
float line_x(const Doc *d, const Para *p, const Laid *l, int line, int at);
int line_at(const Doc *d, const Para *p, const Laid *l, int line, float x);
void line_ends_at(const Para *p, const Laid *l, int at, int end, int *from, int *to);   /* (its line's: before the space it was broken at) */
int line_of(const Laid *l, int at, int end);   /* (end: at the end of one, rather than the next's start, when it's both) */
void look_face(const Look *l, Face **f, double *size, double *rise);
float look_width(const Look *l, const char *s, int n);
int look_text(const Look *l, const char *s, int n, char *out, size_t max);   /* (capitals, when that's how it's seen) */
int field_text(const Doc *d, int kind, int page, char *out, size_t n);
void list_label(const Doc *d, const Set *s, const int *count, char *out, size_t n);
void lay_draw(Paper *pp, Doc *d, int page, int only);   /* (only: -1 all; a text: the others paler) */
void lay_line_draw(Paper *pp, Doc *d, const Para *p, const Laid *l, int line, float x, float y, int page, float pale);
#endif
