/* Deskpad Write: what its window's parts share. The pages drawn and pointed at, the ruler (view.c), typing and moving about
 * (edit.c), what the menus and buttons do to the text (cmds.c), tables (tables.c), its boxes (boxes.c); the window (main.c). */
#ifndef WRITE_H
#define WRITE_H
#include "../works/tools.h"
#include "files.h"
#include "lay.h"

extern Doc *doc;
extern UiWindow *win;
extern Widget *view, *ruler, *status;
extern int zoom;                         /* (per cent; 0: the page's width) */
extern int text;                         /* (the text being typed in: BODY, HEADER, FOOTER) */
extern Pos caret, anchor;                /* (what's chosen is between them) */
extern int at_end;                       /* (the caret's at a line's end, not at the start of the next, where that's the same place) */
extern int marks;                        /* (spaces and paragraphs' ends shown) */

static inline Text *cur(void) { return &doc->text[text]; }
static inline Para *para_at(int i) { return &doc->text[text].p[i]; }
static inline const Set *set_of(int i) { return &doc->set[doc->text[text].p[i].set]; }
static inline Pos first(void) { return pos_cmp(caret, anchor) < 0 ? caret : anchor; }
static inline Pos last(void) { return pos_cmp(caret, anchor) < 0 ? anchor : caret; }
static inline int chosen(void) { return pos_cmp(caret, anchor) != 0; }

void status_tip(const char *t);          /* (said in the status bar: main.c) */

/* ---- view.c ---- */
double scale(void);                      /* (pixels a point) */
void view_draw(Widget *w, Surface *s);
int view_event(Widget *w, XEvent *e);
void ruler_draw(Widget *w, Surface *s);
int ruler_event(Widget *w, XEvent *e);
void in_sight(void);                     /* (the caret) */
void caret_shown_at(int *x, int *y, int *h);
int page_now(void);                      /* (the page the caret's on) */
int place_of(Pos p, int end, double *x, double *y, double *h, int *page);   /* (where on its page, points) */
Pos pos_at(int page, double x, double y, int *end);
Pos line_step(int by, double *goal);     /* (a line up or down, keeping to one column) */
void line_ends(Pos p, Pos *from, Pos *to);
void view_page(int by);
void view_reset(void);
void margin_on(int page);                /* (the header or footer that's typed in is that page's) */
const char *link_here(void);
void follow_link(const char *to);        /* (opened, as the desktop opens what's of its kind) */
int pic_chosen(void);                    /* (a picture, alone: 1) */

/* ---- edit.c ---- */
void refresh(void);                      /* (everything that shows the text) */
void moved(void);                        /* (the caret is: into sight, and what shows how text there looks) */
void go(Pos p, int extend);
void text_go(int which, int page);       /* (into the header, the footer, or back; page: whose, -1 the caret's) */
uint16_t pen(void);                      /* (how what's typed looks) */
void pen_set(uint16_t look);
void type_text(const char *s, int n);
void cut_chosen(const char *what);
int typed(Widget *w, KeySym k, const char *s, int n, unsigned st);
void copy(int cut);
void paste(int plain);
void undo(int redo, int times);
Pos word_from(Pos p, int back);
void choose_word(Pos p);
void edit_closed(void);
void insert_doc(Doc *from);              /* (another document's text where the caret is) */
char *chosen_text(size_t *n);

/* ---- cmds.c ---- */
typedef struct { unsigned set, clear, what; Look l; } Change;
enum { CH_FONT = 1, CH_SIZE = 2, CH_COLOR = 4, CH_BACK = 8, CH_LINK = 16, CH_PLAIN = 32 };
void change_look(Change c, const char *what);
typedef void (*SetChange)(Set *s, const void *arg);
void change_set(SetChange f, const void *arg, const char *what);
void toggle(unsigned flag, const char *what);
void grow(int by);
void align(int a);
void indent(int by);
void list_toggle(int kind);
void list_begin(int kind, int from);     /* (typed as one: "1. ", "- ") */
void style_apply(int i);
void style_from(int i);                  /* (the style made as what's chosen is) */
void insert_break(void);
void insert_field(int kind);
void insert_picture_file(const char *path);
void insert_picture(const void *data, size_t n);
void insert_contents(void);
int contents_there(void);
void painter(int keep);
int painter_on(void);
void painter_used(void);

/* ---- tables.c ---- */
int in_table(void);                      /* (the caret's table, + 1; 0) */
int at_table(void);                      /* (what's chosen begins or ends in one: another can't go there) */
void table_insert(int rows, int cols);
void table_rows(int how);                /* (-1 above, 1 below, 0 out) */
void table_cols(int how);
void table_delete(void);
void table_merge(void);
void table_split(void);
int table_can_merge(void);
void table_look(int what, uint32_t v);   /* (T_...) */
enum { T_FILL, T_LINE, T_LINE_COLOR, T_ALIGN, T_VALIGN, T_HEAD, T_EVEN };
void table_width(int table, int col, int by, int only);   /* (its edge after col moved, twips) */
int cell_step(int by);                   /* (Tab: to the next cell; past the last, another row) */
void cell_range(int *r0, int *c0, int *r1, int *c1);   /* (those chosen) */
int cells_chosen(void);                  /* (what's chosen is in more than one cell of one table) */
typedef struct { Pos a, b; int cells, r0, c0, r1, c1; } Range;   /* (what's chosen: from a to b, or those cells of it) */
Range range_now(void);
int in_range(const Range *r, const Para *p);           /* (a paragraph from a to b: its cell's one of those) */

/* ---- boxes.c ---- */
void font_box(void);
void para_box(void);
void table_box(void);
void link_box(void);
void find_box(int replace);
void find_next(int back);
void page_box(void);
void count_box(void);
void style_box(void);
void symbol_box(void);
void count(const Para *p, int a, int b, long *words, long *letters, long *plain);   /* (added to them; plain: without spaces) */
extern const char *const font_sizes[15];
void boxes_closed(void);

/* ---- main.c ---- */
extern char path[];
void state_changed(void);
void context_menu(int x_root, int y_root);
void set_zoom(int z);
#endif
