/* Pages: drawn once, in points from the top left, and shown on the screen or written as a PDF, which is also what's
 * printed. Text is measured as its font was designed, so what's on a line is the same in both. */
#ifndef WORKS_PAPER_H
#define WORKS_PAPER_H
#include "ui.h"

#include <stdint.h>

/* ---- letters ---- */
typedef struct Face Face;                 /* (a family, bold and italic or not: kept open) */
Face *face_of(const char *family, int bold, int italic);
double face_width(Face *f, double size, const char *s, int len);
double face_ascent(Face *f, double size);
double face_height(Face *f, double size); /* (its letters', top to foot) */
double face_line(Face *f, double size);   /* (from one line to the next, as the font would have it) */
/* how much of s goes on a line that wide (as font_line has it: to a space, or between Chinese and Japanese letters) */
int face_fit(Face *f, double size, const char *s, int len, double w);

/* ---- pages ---- */
typedef struct Paper Paper;
Paper *paper_pdf(const char *path, const char *title, const char *program);   /* (NULL: it can't be written there) */
int paper_done(Paper *p);                 /* the PDF finished: 0 when it's all been written, else it's taken away */
/* on the screen: the page's corner at x, y (logical pixels), so many of them a point; what's outside clip isn't drawn */
Paper *paper_screen(Surface *s, double x, double y, double scale);
void paper_free(Paper *p);                /* (a screen's) */
void paper_page(Paper *p, double w, double h);   /* (a PDF's next page) */
int paper_on_screen(const Paper *p);
double paper_scale(const Paper *p);

enum { LINE_SOLID, LINE_DASHED, LINE_DOTTED };
void paper_fill(Paper *p, double x, double y, double w, double h, RGB c);
void paper_line(Paper *p, double x0, double y0, double x1, double y1, double width, int kind, RGB c);
void paper_poly(Paper *p, const double *xy, int n, RGB c);                              /* (filled) */
void paper_lines(Paper *p, const double *xy, int n, int closed, double width, RGB c);   /* (a line through them) */
void paper_text(Paper *p, Face *f, double size, double x, double y, RGB c, const char *s, int len);   /* (y: its baseline) */
void paper_turned(Paper *p, Face *f, double size, double x, double y, RGB c, const char *s, int len); /* (read upwards) */
void paper_image(Paper *p, double x, double y, double w, double h, const uint32_t *argb, int iw, int ih);   /* (straight alpha) */
void paper_clip(Paper *p, double x, double y, double w, double h);   /* (one at a time) */
void paper_clip_poly(Paper *p, const double *xy, int n);   /* (a PDF's; paper_unclip too) */
void paper_unclip(Paper *p);
/* a space of its own for what's drawn next, until paper_pop: its corner at x, y, each of its points k of those now, and
 * turned so many degrees, clockwise, about the middle of w x h (its own points). One turned doesn't go in another that is */
void paper_push(Paper *p, double x, double y, double k, double turn, double w, double h);
void paper_pop(Paper *p);
void paper_alpha(Paper *p, double a);   /* (what's filled and drawn from here: 1 solid, 0 not there. Text and pictures aren't) */
void paper_link(Paper *p, double x, double y, double w, double h, const char *address);
#endif
