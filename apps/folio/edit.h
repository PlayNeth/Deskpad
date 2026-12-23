/* What's put on a PDF and done to its pages (edit.h's are points from a page's top left, as it's seen), and what's found in one: its contents,
 * its links, its notes, its forms. Each change is one pdf_commit. */
#ifndef FOLIO_EDIT_H
#define FOLIO_EDIT_H
#include "../works/paper.h"
#include "pdf.h"

typedef struct { double x, y, w, h; } Area;

/* ---- marks and notes ---- */
enum { N_HIGHLIGHT, N_UNDERLINE, N_STRIKE, N_INK, N_NOTE, N_TEXT, N_STAMP, N_OTHER, N_KINDS };
typedef struct {
	int num, kind, page;
	Area at;
	Area *part; int nparts;          /* (a mark's lines) */
	uint32_t color;
	double size;                     /* (a text's letters; an ink's line) */
	char *text, *who, *when;
} Note;
Note *notes_on(Pdf *p, int page, int *n);
void notes_free(Note *l, int n);

int note_mark(Pdf *p, int page, int kind, const Area *part, int n, uint32_t color, const char *text);
int note_ink(Pdf *p, int page, double *const *xy, const int *n, int strokes, double width, uint32_t color, int marker);   /* (marker: seen through) */
int note_note(Pdf *p, int page, double x, double y, const char *text, uint32_t color);
int note_text(Pdf *p, int page, Area at, const char *text, double size, uint32_t color);
int note_picture(Pdf *p, int page, Area at, const uint32_t *argb, int w, int h);   /* (straight alpha) */
int note_words(Pdf *p, int num, const char *text);
int note_color(Pdf *p, int page, int num, uint32_t color);
int note_move(Pdf *p, int page, int num, Area to);
int note_delete(Pdf *p, int page, int num);
double text_height(const char *text, double size, double w);   /* (of a text put on a page, in lines that wide) */

/* ---- forms ---- */
enum { F_TEXT, F_CHECK, F_RADIO, F_CHOICE, F_BUTTON, F_SIGN };
typedef struct {
	int num, field, kind, page;      /* (num: the box; field: what it's a box of) */
	Area at;
	char *name, *value, *on;         /* (on: what a check box's or radio button's value is when it's this one) */
	char **option, **means; int noptions;
	int ticked, fixed, lines, password, most, comb, multi, typed;   /* (typed: a choice that isn't in the list can be) */
	double size;
} Field;
Field *fields_on(Pdf *p, int page, int *n);
void fields_free(Field *l, int n);
int field_set(Pdf *p, const Field *f, const char *value);     /* (a check box: its on, or "" for off) */

/* ---- links and contents ---- */
typedef struct { Area at; int page; double y; char *uri; } Link;   /* (page -1: to uri) */
Link *links_on(Pdf *p, int page, int *n);
void links_free(Link *l, int n);
typedef struct { char *title; int level, page; double y; char *uri; } Entry_;
Entry_ *contents_of(Pdf *p, int *n);
void contents_free(Entry_ *l, int n);
char *info_of(Pdf *p, const char *key);  /* ("Title"...: to be freed) */

/* ---- pages ---- */
int pages_turn(Pdf *p, const int *which, int n, int by);
int pages_order(Pdf *p, const int *order, int n, const char *what);   /* (those kept, in their order) */
int pages_insert(Pdf *p, int at, Pdf *from, const int *which, int n);
int pages_blank(Pdf *p, int at, double w, double h);
int pages_picture(Pdf *p, int at, const uint32_t *argb, int w, int h, double pw, double ph);
uint8_t *pages_extract(Pdf *p, const int *which, int n, size_t *size);   /* (another PDF, of those) */
#endif
