/* Deskpad Folio: what its window's parts share. The pages (view.c), typing on them (typed.c), what's beside them (side.c), finding
 * (find.c), the boxes (boxes.c) and the window (main.c). */
#ifndef FOLIO_FOLIO_H
#define FOLIO_FOLIO_H
#include "../../common/util.h"
#include "../works/tools.h"
#include "source.h"

#include <limits.h>
#include <string.h>

extern UiWindow *win;
extern Widget *view, *panel, *status;
extern const Source *src;                /* (NULL: nothing's open) */
extern Pdf *pdf;                         /* (a PDF's insides; NULL: it's another kind, or they can't be read) */
extern char path[PATH_MAX];
int may_change(void);                    /* (a PDF that can be marked, filled in...) */
const char *base_name(void);

/* ---- the view ---- */
enum { FIT_NONE_, FIT_WIDE, FIT_WHOLE };
extern int here;                         /* (the page that's at the middle of it) */
extern int turn, mode, spread;           /* (quarters; LIGHT...; two pages side by side) */
extern int fit_;
extern double zoom;                      /* (per cent: 100 as big as on paper) */
extern int full_on;                      /* (the whole screen) */
void view_opened(int page, double y);
void view_closed(void);
void view_let_go(void);
void view_layout(void);                  /* (its size, or the pages' changed: the same place stays in sight) */
void view_go(int page, double y);        /* (y: points from its top; it's remembered where one was, for Back) */
void view_back(int on);
int view_can_back(int on);
void view_zoom(double pct, int fit);
void view_step(int by);                  /* (to the next page, or the one before) */
void view_place(int *page, double *y);   /* (at its top) */
void view_page_changed(int page);        /* (what's on it: drawn again) */
void view_all_changed(void);
void view_draw(Widget *w, Surface *s);
int view_event(Widget *w, XEvent *e);
int view_key(Widget *w, KeySym k, const char *c, int n, unsigned st);
void view_thumb(Surface *s, int page, int x, int y, int w, int h);   /* (small, as big as goes in there) */
void view_worked(Work *w);
double view_scale(void);                 /* (its pixels, a point) */
void to_view(int page, double x, double y, double *vx, double *vy);
int from_view(double vx, double vy, double *x, double *y);   /* (which page; -1) */
PageText *text_of(int page);             /* (NULL: it's being got) */
double page_w(int i), page_h(int i);     /* (points) */

/* ---- what's chosen ---- */
int words_chosen(void);
char *words_taken(void);                 /* (to be freed) */
void words_all(void), words_copy(void);
void words_show(int page, int from, int to);   /* (chosen, and brought into sight) */
int areas_of(const PageText *t, int a, int b, Area **out);   /* (letters a to b: a box for each line) */
void mark_words(int kind);
extern int note_on, note_page;           /* (a note that's chosen: its number, 0; and its page) */
const Note *note_now(void);
void note_pick(int page, int num);

/* ---- tools ---- */
enum { T_SELECT, T_HAND, T_HIGHLIGHT, T_UNDERLINE, T_STRIKE, T_PEN, T_NOTE, T_TEXT, T_STAMP };
extern int tool, tool_stays;             /* (stays: it was double-clicked) */
extern uint32_t mark_color, pen_color, text_color;
extern double pen_width, text_size;
void tool_set(int t);
void stamp_arm(uint32_t *px, int w, int h);      /* (a picture to be put where it's clicked: its pixels are the view's then) */

/* ---- typed on a page ---- */
typedef struct { int lines, comb, most, password, align, grows, note; } TypedAs;   /* (grows: as tall as its lines; note: a slip of paper beside the page's own) */
void typed_begin(int page, Area at, const char *text, double size, uint32_t color, TypedAs as, void (*done)(const char *text, Area at));   /* (done: NULL, it's let go of) */
int typed_on(void), typed_changed(void);
int typed_page(void);
Area typed_at(void);
void typed_draw(Surface *s);
void typed_press(double x, double y, int more, int times);
void typed_key(KeySym k, const char *c, int n, unsigned st);
void typed_end(int keep);
void typed_paste(const char *s, size_t n);

/* ---- the document changed (main.c) ---- */
void changed(int page);                  /* (after an edit that's done: page -1: all of them) */
void page_says(char *t, size_t n);
void taken_out(void);                    /* (words that mustn't stay in the file: it'll be written anew) */
void refresh(void);
void go_uri(const char *uri);
void status_say(const char *t);          /* ("": as usual) */
void field_go(int page, int num, int by);        /* (the next to be filled in) */
void field_clicked(int page, const Field *f, int x_root, int y_root);

/* ---- beside ---- */
enum { SIDE_PAGES, SIDE_CONTENTS, SIDE_NOTES, SIDE_FOUND };
extern int side_shows;
void side_opened(void);
void side_changed(int pages);            /* (the notes; and the pages) */
void side_follow(void);                  /* (the page one's at) */
void side_draw(Widget *w, Surface *s);
int side_event(Widget *w, XEvent *e);
int side_key(Widget *w, KeySym k, const char *c, int n, unsigned st);
enum { P_LEFT = 700, P_RIGHT, P_DELETE, P_EXTRACT, P_BLANK, P_INSERT };
void pages_do(int what);                 /* (to those chosen) */
void pages_moved(int to);                /* (those chosen, to before that one) */
void side_choose(int from, int n);
int *pages_chosen(int *n);               /* (to be freed; the one one's at when none is) */

/* ---- finding ---- */
typedef struct { int page, from, to; char *around; int at, len; } Found;   /* (around: some of the text it's in, and where it is in that) */
extern Found *found; extern int nfound, found_at, finding;
void find_start(const char *what, int same_case, int whole, int by);   /* (what's found already: the next one, or the one before) */
void find_step(int by);
void find_stop(void);
void find_worked(Work *w);
int find_on(int page, const PageText *t, int (**out)[2]);   /* (those on a page: from, to) */

/* ---- boxes ---- */
void note_box(int page, int num, double x, double y);   /* (num 0: a new one there) */
void password_box(const char *name, int again, void (*done)(const char *));
void props_box(void);
void sign_box(void);
void boxes_closed(void);

enum { TAG_VIEW, TAG_THUMB, TAG_TEXT, TAG_FIND };

int thumb_main(int argc, char **argv);   /* (--thumbnail IN OUT SIZE: thumb.c) */
#endif
