/* Deskpad Sheet: what its window's parts share. The cells drawn and pointed at (grid.c), typed in (edit.c), and what the
 * menus and buttons do to them (cmds.c); the window itself, its menus and files (main.c). */
#ifndef SHEET_H
#define SHEET_H
#include "../works/paper.h"
#include "../works/tools.h"
#include "book.h"
#include "files.h"

extern Book *book;
extern UiWindow *win;
extern Widget *grid, *fbar, *status, *namebox;
extern int zoom;                        /* (per cent) */

static inline Tab *cur(void) { return book->tab[book->active]; }
static inline int gcol(int c) { return GC(book->active, c); }

/* ---- grid.c ---- */
Rect chosen(void);                      /* the cells chosen, those joined to them taken in */
Rect merged(int r, int c);              /* (the cells joined there, or the one) */
int col_width(int c);                   /* (as shown) */
int row_height(int r);
void rule(Drawable d, int x, int y, int len, int upright, int kind, RGB c);   /* (a border's line: L_...) */
void choose(int r, int c, int extend);  /* (goes there, and into sight; extend: from where it was to there) */
void choose_rect(Rect q);
void in_sight(int r, int c);
void sheet_go(int slot);                /* (another sheet) */
void refresh(void);                     /* everything that shows the cells */
void step(int dr, int dc, int jump, int extend, int *r, int *c);
int fit_cell(int r, int c);              /* (how wide its column must be to show it) */
int fit_column(int c);                  /* (as wide as what's in it needs) */
void grid_draw(Widget *w, Surface *s);
int grid_event(Widget *w, XEvent *e);
void grid_start(void);
void cell_rect(Rect q, int *x, int *y, int *w, int *h);
/* a cell's corner in the window, though it be out of sight up or to the left (0: by more than `far`, or beyond the other way) */
int cell_corner(int r, int c, int far, int *x, int *y);
void cell_under(int x, int y, int *r, int *c, int *dx, int *dy);   /* (the cell there, and how far into it, at 100%) */
void cells_area(int r, int c, int *x, int *y, int *w, int *h);     /* (where the cells are that scroll as that one does) */
const Style *style_at(int r, int c);     /* (as it looks: good until a few more are asked for) */
const Style *own_style(int r, int c);    /* (what it has itself) */

/* ---- edit.c ---- */
enum { ED_NONE, ED_ENTER, ED_EDIT };    /* (typing over a cell: the arrows go on to the next; or in it: they move in the text) */
typedef struct {
	int mode, bar;                  /* (bar: up in the formula bar) */
	char *t;
	int n, cap, caret, anch;
	int slot, r, c;
	int from, to, pr, pc, qr, qc;   /* (a reference being pointed at: its place in the text, and the cells) */
	int wrong;                      /* (it didn't make a formula) */
	int ncomp, comp, word;          /* (functions that begin so: the first of them shown, the one lit, where the word starts) */
	int fn[40];                     /* (more than are shown: the best of them come first) */
} Edit;
extern Edit ed;
typedef struct { int from, to, slot; Rect q; RGB c; } Ref;
int edit_refs(Ref *out, int max);       /* the references in what's typed */
void edit_begin_typing(const char *chars, int n);
void edit_open(int in_bar);             /* (F2, a double click: what the cell has) */
int edit_commit(void);                  /* 1 when there's nothing left being typed */
void edit_cancel(void);
int edit_key(KeySym sym, const char *chars, int n, unsigned state);
int edit_points(void);                  /* (a cell clicked now would go into the formula) */
void edit_point(int r, int c, int extend);
void edit_caret_in_bar(void);   /* (the grid's draw, when it's typed there) */
void edit_draw_text(Surface *s, BFont *f, int x, int y, int w, int h, int with_caret, int hold);
int edit_index_at(BFont *f, int x, int y);   /* (x, y: from where its text begins) */
void edit_draw_pop(Surface *s, int x, int y);
int edit_pop_event(XEvent *e);
char *cell_source(int slot, int r, int c);   /* (what's in it as it's typed; malloc'd) */
void fbar_draw(Widget *w, Surface *s);
int fbar_event(Widget *w, XEvent *e);
int edit_type(int slot, int r, int c, const char *text);
void edit_insert_text(const char *s, int n);

/* ---- fnhelp.c ---- */
const char *fn_about(int fn);           /* (what it does, in a few words) */
int fn_hint_draw(Surface *s, int x, int y);   /* (its arguments, while the caret's among them; 0: it's in none) */

/* ---- cmds.c ---- */
typedef struct { unsigned set, clear, what; Style s; } Look;
enum { LOOK_FONT = 1, LOOK_SIZE = 2, LOOK_H = 4, LOOK_V = 8, LOOK_FMT = 16, LOOK_COLOR = 32, LOOK_FILL = 64, LOOK_ALL = 128 };
void look(Look l, const char *what);
typedef uint16_t (*Restyle)(uint16_t st, int r, int c, const Rect *q, const void *arg);
void restyle(Restyle f, const void *arg, const char *what);   /* (each cell chosen; arg NULL: it goes by where it is) */
void look_borders(int how);             /* (as its menu has them) */
void look_decimals(int more);
void cmd_copy(int cut);
void cmd_paste(int how);                /* (0 all, 1 values, 2 looks, 3 turned) */
void paste_others(void);                /* (what isn't this program's own) */
void cmd_clear(int looks);
void cmd_fill(Rect from, Rect to);
void cmd_fill_way(int right);
void cmd_insert(int rows, int out);
void cmd_merge(void);
void cmd_refresh(int all);              /* (the pivot table the cell's in, or all there are) */
void cmd_sort(int down);
void cmd_sum(const char *name);
void cmd_freeze(void);
void cmd_find(int replace);
void cmd_find_next(void);
void cmd_painter(int keep);
int painter_on(void);
void painter_used(void);
void tab_menu(int slot, int x_root, int y_root);
void tab_add(void);
void tab_rename(int slot);
void ants(Rect *q, int *slot);          /* (what's been copied, while it's marked: slot -1 none) */
void ants_off(void);
void cmds_closed(void);

Rect table_at(int r, int c);            /* (to the empty rows and columns round it) */

/* ---- filter.c ---- */
void cmd_filter(void);
void filter_open(int c);
void filter_again(int all);
void filter_closed(void);
void cmd_hide(int rows, int show);

/* ---- format.c ---- */
void format_cells(int page);            /* (0 number, 1 alignment, 2 font, 3 border, 4 fill) */
void format_closed(void);

/* ---- chart.c ---- */
void chart_draw(Paper *p, const Chart *c, double x, double y, double w, double h, double k);   /* (k: how large its letters are, 1 as designed) */
void series_name(const Series *s, int i, char *out, size_t n);

/* ---- conddraw.c ---- */
void icon_draw(Paper *p, double x, double y, double size, int set, int k);
double cond_icon(double h, double u);
void cond_draw(Paper *p, const CondLook *l, int h_, double x, double y, double w, double h, double u);   /* (a cell's bar and icon, under its text; h_: how that's put, H_...; u: a point) */

/* ---- shade.c ---- */
/* a cell's fill that goes from one colour to another: the cell, then what's to be drawn of it (over: a colour laid on it as on
   a chosen cell's, white none) */
void shade_draw(Surface *s, const Grad *g, int bx, int by, int bw, int bh, int x, int y, int w, int h, RGB over);
void shade_paper(Paper *p, const Grad *g, double bx, double by, double bw, double bh, double x, double y, double w, double h);

/* ---- condui.c ---- */
void cond_box(void);                    /* (Conditional Formatting, for what's chosen) */
void conds_closed(void);
void conds_follow(void);                /* (the book's changed: so may its rules have) */

/* ---- pics.c ---- */
void pic_draw(Paper *p, const Chart *c, double x, double y, double w, double h);
void picture_insert(const char *dir);   /* (one from there) */
void picture_paste(void);
int over_copy(int cut);                 /* (the chart or picture chosen; 0: none is) */
void over_paste(void);                  /* (one copied, else whatever's on the clipboard) */
void over_forget(void);                 /* (what's been copied isn't it any more) */

/* ---- chartui.c ---- */
extern int chart_on;                    /* (the chart or picture chosen, -1: none) */
void over_drop(const char *what);       /* (it's taken away) */
void charts_draw(Surface *s);           /* (those in sight, over the cells) */
int charts_event(XEvent *e);            /* (first look at what's done over the cells: 1: it was a chart's) */
int charts_key(KeySym k);
void chart_insert(void);
void chart_edit(void);
void charts_closed(void);

/* ---- print.c ---- */
void page_setup(void);
void page_setup_closed(void);

/* ---- main.c ---- */
enum { FMT_GENERAL, FMT_NUMBER, FMT_MONEY, FMT_PERCENT, FMT_DATE, FMT_TIME, FMT_DATETIME, FMT_SCIENCE, FMT_FRACTION, FMT_TEXT, FMT_KINDS };
int format_kind(const char *f);         /* (-1: none of those) */
extern char path[];                     /* (the file; "": none yet) */
void state_changed(void);               /* (the title, the boxes and buttons, the status bar) */
void set_zoom(int pct);
void context_menu(int what, int x_root, int y_root);   /* (0 cells, 1 columns, 2 rows, 3 a chart or a picture) */
#endif
