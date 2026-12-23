/* Printing, for any of Works' programs: the page's settings, a look at the pages, a PDF, and the printers (CUPS). */
#ifndef WORKS_PRINT_H
#define WORKS_PRINT_H
#include "paper.h"

/* what's printed: a document's pages, laid out again each time they're counted */
typedef struct {
	const char *title, *program;              /* (the document's name; "Deskpad Sheet") */
	int (*pages)(void);
	void (*size)(int page, double *w, double *h);
	void (*draw)(Paper *p, int page);
	int (*here)(void);                        /* (the page one's at, from 0) */
	void (*setup)(void);                      /* (its Page Setup) */
	int (*make)(const char *path, const char *which);   /* (NULL, or it writes the PDF itself: a mark for each page wanted, NULL all; 0 when it did) */
} Prints;

void print_dialog(UiWindow *owner, const Prints *j);
void print_now(UiWindow *owner, const Prints *j);       /* (all of it, on the usual printer) */
void print_preview(UiWindow *owner, const Prints *j);
void print_preview_again(void);                         /* (the settings changed, or the document: drawn once more) */
void print_pdf(UiWindow *owner, const Prints *j, const char *start, const char *name);
void print_closed(void);                                /* (the document goes: so do its windows) */

/* the papers there are: names and sizes, points */
typedef struct { const char *name; double w, h; } PaperSize;
extern const PaperSize paper_sizes[];
extern const int npaper_sizes;
int paper_size_of(double w, double h);                  /* (-1: another) */

/* Page Setup's first page, in a sheet's: paper, which way, margins (shown as the country measures) */
typedef struct { double w, h, left, right, top, bottom, head, foot; int across; } PageShape;
void shape_page(UiSheet *s, int tab, const PageShape *p, int heads);
int shape_read(PageShape *p);                           /* (0: the margins leave no room, which has been said) */
#endif
