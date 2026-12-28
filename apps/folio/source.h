/* What Folio opens, whatever kind of file it is: pages, each with a size, a picture of any part of it at any scale, and its words with where
 * each letter is. Pictures and words are made on a thread of their own (work.c), but a book's, which is laid out and drawn here. */
#ifndef FOLIO_SOURCE_H
#define FOLIO_SOURCE_H
#include "../works/paper.h"
#include "edit.h"

#include <stdint.h>

typedef struct { int from; float x, y, w, h; } Letter;      /* (from: its byte in the text; points from the page's top left) */
typedef struct { char *t; Letter *g; int n; } PageText;      /* (n letters; t ends where the last does) */
void pagetext_free(PageText *t);

enum { SRC_NONE, SRC_PDF, SRC_BOOK, SRC_COMIC, SRC_PICTURE, SRC_DJVU };
enum { LIGHT, DARK, SEPIA };

typedef struct Source {
	int kind;
	int (*pages)(void);
	void (*size)(int page, double *w, double *h);
	/* (on the worker) w x h of a page's pixels from x, y at that many pixels a point: malloc'd, 0xffRRGGBB */
	uint32_t *(*render)(int page, double scale, int x, int y, int w, int h);
	PageText *(*text)(int page);                        /* (on the worker, but a book's) */
	void (*draw)(Paper *p, int page);                   /* (a book's, here) */
	void (*close)(void);
} Source;

/* each: 0, or why not (translated) in err */
const Source *comic_open(const char *path, char *err, size_t n);
const Source *djvu_open(const char *path, char *err, size_t n);
const Source *book_open(const char *path, char *err, size_t n);
int djvu_have(void);                     /* (DjVuLibre's there) */

/* ---- a PDF's pictures and words are Poppler's (pop.c) ---- */
int pop_have(void);
void pop_load(uint8_t *data, size_t n, const char *password);   /* (on the worker; the bytes are its from then) */
uint32_t *pop_render(int page, double scale, int x, int y, int w, int h);
PageText *pop_text(int page);
void pop_close(void);

/* ---- a book ---- */
extern double book_size;                 /* (its letters: points) */
extern int book_sans;
void book_again(void);                   /* (laid out once more, by those) */
extern int book_words_only;
int book_at(int page);                   /* (what's at a page's top, as a number that stays the same however it's laid out) */
int book_page(int at);
Link *book_links(int page, int *n);
Entry_ *book_contents(int *n);
const char *book_title(void), *book_author(void);
Entry_ *djvu_contents(int *n);

/* ---- the worker ---- */
enum { JOB_LOAD, JOB_RENDER, JOB_TEXT };
typedef struct Work {
	int what, page, rank, tag;       /* (rank: the lower the sooner; tag: the asker's) */
	double scale;
	int x, y, w, h, mode, turn;      /* (mode: LIGHT...; turn: the view's own, 0-3 quarters: x, y, w, h are as it's seen then) */
	int fw, fh, stamp;               /* (all of the page, before it's turned: its pixels; stamp: the asker's, for it to know what's old) */
	int gen;                         /* (of the document: what's for an older one is let go of) */
	uint32_t *px;
	PageText *text;
	uint8_t *data; size_t n;
	char password[256];
	struct Work *next;
} Work;
void work_start(void (*done)(Work *w));  /* (done: here, in the toolkit's loop; what's in w is its to take or it's freed) */
void work_source(const Source *s);       /* (waits for what's being done; the rest is dropped. NULL: none) */
void work_ask(Work w);
void work_drop(int what, int tag);       /* (those not begun) */
void work_hold(int hold);                /* (1: nothing's being made, nor will be till 0: the source can be used here) */
void work_stop(void);
void tinted(uint32_t *px, size_t n, int mode);
#endif
