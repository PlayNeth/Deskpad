/* Deskpad Show: what its window's parts share. The slide being worked on (stage.c), the slides beside it and the notes below
 * (panel.c), text in a shape (words.c), what the menus do (acts.c), the boxes (boxes.c), the show itself (play.c), and the
 * window (main.c). */
#ifndef SHOW_H
#define SHOW_H
#include "../works/tools.h"
#include "deckfile.h"

extern Deck *deck;
extern UiWindow *win;
extern Widget *view, *panel, *notes, *status;
extern int zoom;                         /* (per cent; 0: as big as it goes) */

/* what's chosen: shapes of the slide, or, while one's text is typed in, a place in that */
enum { MAX_SEL = 512, IN_NONE = -1, IN_NOTES = -2 };
extern int sel[MAX_SEL], nsel;
extern int in_text;                      /* (the shape whose text it is; IN_NOTES; IN_NONE) */
extern Pos caret, anchor;
extern int at_end;                       /* (the caret's at a line's end, not at the next one's start) */

static inline const Slide *slide(void) { return deck->slide[deck->at]; }
static inline const Shape *shape_at(int i) { return &deck->slide[deck->at]->s[i]; }
static inline Slide *own(void) { return deck_own(deck, deck->at); }
static inline Pos first(void) { return pos_cmp(caret, anchor) < 0 ? caret : anchor; }
static inline Pos last(void) { return pos_cmp(caret, anchor) < 0 ? anchor : caret; }
static inline int marked(void) { return in_text != IN_NONE && pos_cmp(caret, anchor) != 0; }

/* ---- stage.c ---- */
void stage_draw(Widget *w, Surface *s);
int stage_event(Widget *w, XEvent *e);
int stage_key(Widget *w, KeySym k, const char *s, int n, unsigned st);
double stage_scale(void);
void stage_reset(void);
int stage_dragging(void);
void stage_let_go(void);
void stage_arm(int kind, const char *geom, int arrow);   /* (the next drag makes one; kind -1: nothing) */
int stage_armed(void);
const char *stage_geom(void);
void picked_only(int i);                 /* (-1: nothing) */
int is_picked(int i);
void picked_box(double *x, double *y, double *w, double *h);   /* (round all that's chosen) */
void leave_text(void);
void enter_text(int i, int all);         /* (all: its text chosen) */
void link_says(const char *to, char *out, size_t n);   /* ("Next slide", "4  Plans"; an address as it is) */
void link_follow(const char *to);        /* (opened, or that slide gone to) */
const char *link_here(void);             /* (the one the caret's in, or the pointer's on: "", none) */
const char *link_shown(int i, double x, double y);   /* (the one the show has there, on that slide) */
void thing_new(int kind, const char *geom, int arrow, double x, double y, double w, double h);

/* ---- words.c ---- */
const Text *words(void);                 /* (the text being typed in) */
Text *words_own(void);
void words_lay(TextLay *t);
uint16_t pen(void);
void pen_set(uint16_t k);                /* (0xffff: as what's before it) */
void words_go(Pos p, int extend);
void words_changed(void);                /* (after a change: a shape that grows does) */
int words_key(KeySym k, const char *s, int n, unsigned st);
Pos words_at(double x, double y, int *end);      /* (in the text's own points) */
int words_place(Pos p, int end, double *x, double *y, double *h, double *asc);
void words_choose(Pos p, int para);      /* (the word there, or its paragraph) */
void words_type(const char *s, int n);
void words_cut(const char *what);
void words_over(Paper *p, const TextLay *t, const Text *x, int caret_too);   /* (what's chosen, and the caret) */
Pos text_in(Text *t, Pos at, const char *s, int n, uint16_t look);
Pos text_out(Text *t, Pos a, Pos b);
void marked_out(Text *t);                /* (what's chosen in the text being typed in, t) */
int cell_go(int by);
char *words_taken(size_t *n);
Text words_copy(void);
void words_put(const Text *from, Doc *pool);   /* (another text, where the caret is; its looks are pool's) */

/* ---- acts.c ---- */
typedef struct { unsigned set, clear, what; Look l; } Change;
enum { CH_FONT = 1, CH_SIZE = 2, CH_COLOR = 4, CH_LINK = 8, CH_GROW = 16, CH_SHRINK = 32 };
void change_look(Change c, const char *what);
void toggle(unsigned flag, const char *what);
typedef void (*SetChange)(Set *s, const void *arg);
void change_set(SetChange f, const void *arg, const char *what);
void align(int a);
void indent(int by);
void list_toggle(int kind);
const Look *look_now(void);
const Set *set_now(void);
typedef void (*ShapeChange)(Shape *s, const void *arg);
void change_shapes(ShapeChange f, const void *arg, const char *what);
void fill_with(Paint p);
void line_with(uint32_t c);
void copy(int cut);
void paste(int plain);
void delete_picked(void);
void duplicate_picked(void);
void pick_all(void);
void order(int how);                     /* (-2 to the back, -1, 1, 2 to the front) */
void line_up(int how);                   /* (0 left, 1 middle, 2 right, 3 top, 4 middle, 5 bottom, 6 across, 7 down) */
void nudge(double dx, double dy);
void picture_put(const void *data, size_t n);
char *file_whole(const char *path, size_t *n);   /* (NULL: it can't be read) */
void picture_file(const char *path);
void field_put(int kind);
void undo(int redo, int times);
/* slides */
void slide_go(int i);
void slides_new(int layout);
void slides_copy(int cut);
void slides_delete(void);
void copied_forget(void);                /* (another presentation's here: what was copied is on the clipboard still) */
void slides_duplicate(void);
void slides_hide(void);
void slides_layout(int layout);
void slides_move(int to);                /* (those chosen, to before that one) */
/* a table's */
int table_now(int *r, int *c);           /* (the table typed in, or chosen alone: its shape; IN_NONE) */
void table_rows(int how);                /* (-1 above, 1 below, 0 out) */
void table_cols(int how);
void table_fill(uint32_t c);
void table_merge(void);
void table_split(void);
int caret_shown_at(int *x, int *y, int *h);
void find_go(const char *what, int same, int back);
int replace_all(const char *what, const char *with, int same);
int replace_one(const char *what, const char *with, int same);

/* ---- panel.c ---- */
extern char *chosen_slides;              /* (one for each) */
void panel_draw(Widget *w, Surface *s);
int panel_event(Widget *w, XEvent *e);
int panel_key(Widget *w, KeySym k, const char *s, int n, unsigned st);
void panel_show(int i);                  /* (in sight) */
void panel_only(int i);
int panel_count(void);
void panel_forget(void);                 /* (the pictures of them) */
void notes_draw(Widget *w, Surface *s);
int notes_event(Widget *w, XEvent *e);

/* ---- boxes.c ---- */
void design_box(void);
void back_box(void);
void turn_box(void);
void table_box(void);
void table_in(int rows, int cols);
void link_box(void);
void find_box(int replace);
void page_box(void);
void place_box(void);
void boxes_closed(void);
void design_closed(void);                /* (the slides are of another size: what it shows isn't) */
extern int paper_kind;                   /* (printed: 0 slides, 1 their notes, 2, 3, 6: so many a page) */

/* ---- chartbox.c ---- */
void chart_insert(void);
void chart_edit(void);                   /* (the one that's chosen) */
int chart_now(void);                     /* (which that is; IN_NONE) */
void chartbox_closed(void);

/* ---- play.c ---- */
void play(int from);
void play_stop(void);

/* ---- main.c ---- */
extern char path[];
void status_tip(const char *t);          /* (said in the status bar) */
void refresh(void);                      /* (everything that shows the slide) */
void context_menu(int x_root, int y_root);
void slide_menu(int x_root, int y_root);
void set_zoom(int z);
#endif
