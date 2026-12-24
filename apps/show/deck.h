/* Deskpad Show's document: slides, each a pile of shapes; the designs behind them; and undoing. No window here. What's in a
 * shape is Write's text: paragraphs whose looks are in the pools of a Write document (deck->pool). */
#ifndef SHOW_DECK_H
#define SHOW_DECK_H
#include "../works/plot.h"
#include "../write/lay.h"
#include "../write/text.h"

/* ---- what's painted ---- */
enum { PAINT_NONE, PAINT_SOLID, PAINT_SHADE, PAINT_ROUND, PAINT_PIC };
#define STOPS 6
typedef struct {
	uint8_t kind, nstop, clear;      /* (clear: how see-through, per cent) */
	int16_t angle;                   /* (which way a shade goes: 0 to the right, 90 down) */
	int pic;                         /* (pool->pic + 1) */
	uint32_t c;
	struct { uint32_t c; int at; } stop[STOPS];   /* (at: per cent) */
} Paint;

/* ---- charts ---- */
/* one as it came: what it shows, to be drawn, and all the parts its file had for it (the workbook it's edited with, its
 * finer looks), which go back into a file of the same kind as they were */
typedef struct { char *id, *kind, *to; int part; } ChartLink;   /* (a part's relation: to another of them, or (part -1) out of the file) */
typedef struct { char *dir, *name, *type; void *data; size_t n; ChartLink *link; int nlink; } ChartPart;   /* (the first is the chart itself) */
typedef struct { int ref, from; Plot plot; ChartPart *part; int npart; } ChartDoc;   /* (from: DECK_ODP or DECK_PPTX; DECK_KINDS: made or changed here, and it has no parts) */

/* ---- shapes ---- */
enum { SH_SHAPE, SH_LINE, SH_PIC, SH_TABLE, SH_CHART };
enum { HOLD_NONE, HOLD_TITLE, HOLD_SUBTITLE, HOLD_BODY, HOLD_DATE, HOLD_FOOTER, HOLD_NUMBER };   /* (what the slide's layout keeps it for) */
enum { TIP_NONE, TIP_ARROW, TIP_OPEN, TIP_ROUND, TIP_DIAMOND };
enum { FIT_NONE, FIT_SHRINK, FIT_GROW };   /* (text that's too long: as it is; smaller; the shape grows) */
enum { P_LINE, P_MOVE, P_CLOSE };
typedef struct { float x, y; int op; } PathPoint;   /* (parts of its width and height) */
typedef struct {
	uint8_t kind, hold, flipx, flipy, valign, fit, wrap, shadow, dash, tip0, tip1, nadj;
	char geom[40], name[64];         /* (geom: PowerPoint's name for the outline; "" with a path: its own) */
	double x, y, w, h, turn;         /* (points; degrees, clockwise) */
	Paint fill;
	uint32_t line;                   /* (AUTO_COLOR: none) */
	float line_w;
	int pic;                         /* (pool->pic + 1) */
	float crop[4];                   /* (left, top, right, bottom: parts of it) */
	int adj[8];                      /* (what its outline's yellow handles set, as PowerPoint counts it) */
	PathPoint *path; int npath;
	Text text;
	float in[4];                     /* (between the text and the edges) */
	Table *table;                    /* (its text's paragraphs say which cell they're in) */
	ChartDoc *chart;                 /* (never changed: its copies share it) */
	uint32_t link;                   /* (where a click on it goes: pool->word, as a text's; 0: nowhere) */
	char *alt;                       /* (what a picture shows, said for who can't see it; NULL) */
	struct { float w, room, k; int n; } fits;   /* (how much smaller its text was found to go in, till it changes) */
} Shape;

enum { TRANS_NONE, TRANS_FADE, TRANS_PUSH, TRANS_WIPE, TRANS_COVER, TRANS_SPLIT, TRANS_KINDS };
enum { LAY_TITLE, LAY_CONTENT, LAY_TWO, LAY_HEAD, LAY_EMPTY, LAY_KINDS };
typedef struct {
	int ref;                         /* (how many states have it: one that's in more isn't changed, but copied) */
	int serial;                      /* (another whenever it changes) */
	int id;                          /* (its own, wherever it's moved to and whatever's changed: what links to it say) */
	int design, layout, hidden, plain;   /* (plain: without the design's own shapes) */
	Paint back;                      /* (PAINT_NONE: the design's) */
	Shape *s; int n;
	Text notes;
	int trans; float secs, stay;     /* (stay: goes on by itself after so many seconds; 0: when it's told to) */
} Slide;

enum { C_DARK1, C_LIGHT1, C_DARK2, C_LIGHT2, C_ACCENT1, C_LINK = C_ACCENT1 + 6, C_SEEN, C_COLORS };
typedef struct {
	char name[64], head[48], body[48];   /* (its fonts) */
	uint32_t color[C_COLORS];
	uint32_t title, words;           /* (the text's colours) */
	Paint back;
	Shape *s; int n;
	double at[4][4];                 /* (x, y, w, h: a title slide's title and subtitle; the others' title and body) */
	uint8_t align, title_align, bold;   /* (a title slide's; the others' titles') */
	int size[3];                     /* (half points: a title slide's title, a title, the body) */
} Design;

typedef struct { Slide **slide; int n, at; double w, h; char what[64]; } State;
enum { LOST_MOTION = 1, LOST_CHARTS = 2, LOST_MEDIA = 4, LOST_SMART = 8, LOST_NOTE = 16, LOST_CODE = 32, LOST_OTHER = 64, LOST_HIDDEN = 128, LOST_LINKS = 256, LOST_CELLS = 512, LOST_DAMAGED = 1024 };
typedef struct {
	Doc *pool;                       /* (looks, settings, lists, pictures, addresses) */
	double w, h;
	Slide **slide; int n;
	Design *design; int ndesign;     /* (never taken away: slides have them by number) */
	State *undo, *redo; int nundo, nredo;
	int depth, changed, serial, join, was;   /* (serial: goes up at every change) */
	int at;                          /* (the slide being worked on: undone back to) */
	unsigned lost;
	char title[256];
} Deck;

Deck *deck_new(void);                /* (no slides, no designs) */
void deck_free(Deck *d);
Slide *slide_new(Deck *d);
int slide_id(void);                  /* (one no slide has yet) */
const char *slide_title(const Slide *s, char *out, size_t n);   /* ("": it has none) */
/* links within a presentation: "#next", "#previous", "#first", "#last", "#end" (of the show), "#slide-12" (that id) */
void link_to(const Slide *s, char *out, size_t n);
int link_goes(const Deck *d, const char *to, int from);   /* (to which slide, from that one; d->n: the show's end; -1: nowhere) */
/* the first five, as PowerPoint names them (hlinkshowjump?jump=...) and OpenDocument does (presentation:action) */
enum { JUMPS = 5 };
typedef struct { const char *to, *pptx, *odp; } Jump;
extern const Jump jumps[JUMPS];
Slide *slide_copy(Deck *d, const Slide *s);
void slide_drop(Slide *s);
void deck_put(Deck *d, int i, Slide *s);      /* (in before i; its one reference is the deck's) */
void deck_take(Deck *d, int i);
Slide *deck_own(Deck *d, int i);              /* (to be changed: a copy of its own if another state has it) */
int deck_design(Deck *d, const Design *g);    /* (its shapes are the deck's from then) */

void deck_fit(Deck *d, double w, double h);   /* (slides of another size, what's on them by it) */
Shape shape_brought(Deck *d, const Deck *from, const Shape *s);   /* (a copy, of what's in another presentation) */
Slide *slide_brought(Deck *d, const Deck *from, const Slide *s);   /* (with its design) */

void deck_begin(Deck *d, const char *what);
void deck_end(Deck *d);
void deck_join(Deck *d, int key);             /* (the next change goes with the last, if that had the same key) */
int deck_undo(Deck *d, int redo);
void deck_forget(Deck *d);

Shape shape_new(int kind, double x, double y, double w, double h);
Shape shape_copy(const Shape *s);
ChartPart *chart_part(ChartDoc *c, const char *dir, const char *name, const char *type);   /* (one more) */
void chart_drop(ChartDoc *c);
void shape_free(Shape *s);
Shape *slide_add(Slide *s, Shape in);         /* (on top; its own from then) */
void slide_cut(Slide *s, int i);
void slide_raise(Slide *s, int from, int to);
int paint_is(const Paint *a, const Paint *b);
Paint paint_solid(uint32_t c);

/* ---- what a design gives ---- */
int deck_ndesigns(void);
int deck_usual(Deck *d, int which);           /* (one of ours: its number in the deck, there from now) */
const char *design_name(int which);           /* (N_) */
Para hold_para(Deck *d, const Design *g, int hold, int first);   /* (an empty paragraph, as text there begins; first: on a title slide) */
void slide_lay(Deck *d, Slide *s, int layout);   /* (its title and texts put where that layout has them; what's missing added) */
void slide_design(Deck *d, Slide *s, int design);
uint16_t deck_list(Deck *d, const List *l);     /* (its number + 1: one like it that's there, or a new one) */
extern const int level_part[9];              /* (how big each level's letters are: per cent of the first's) */
void level_set(Deck *d, Set *s, int level, int kind);   /* (a list's paragraph that deep: N_BULLET..., or -1) */
uint16_t plain_look(Deck *d, const Design *g, int size);
const char *shape_words(const Shape *s, char *out, size_t n);    /* (its text, in a line) */
int shape_blank(const Shape *s);

/* ---- geom.c ---- */
typedef struct { double *xy; int n, cap; struct { int from, closed; } sub[64]; int nsub; } Path;
void geom_path(const Shape *s, Path *p);      /* (0, 0 to w, h, flipped as it's flipped) */
void geom_text(const Shape *s, double r[4]);  /* (x, y, w, h: where text goes in it) */
/* a path's points, one more; and a curve from x0, y0 by two handles to its end (q) */
void path_point(Shape *s, double x, double y, int op);
void path_curve(Shape *s, double x0, double y0, const double *q);
int geom_known(const char *g);
int geom_open(const char *g);                 /* (a line, a bracket: nothing to fill) */
int geom_adj(const char *g, int *adj);        /* (how many, and what they are to begin with) */
int geom_handle(const Shape *s, int i, double *x, double *y);
void geom_drag(Shape *s, int i, double x, double y);

/* ---- draw.c ---- */
typedef struct { int p, line; float x, y; } TextLine;
typedef struct { TextLine *l; int n, cap; double x, y, w, k, h; } TextLay;   /* (its corner in the shape; k: how much smaller; the rest in its own points) */
void text_lay(Deck *d, const Shape *s, int page, TextLay *out);
double table_heights(Deck *d, const Shape *s, int page, double *row);   /* (points; the whole) */
void cell_rect(const Shape *s, const double *row, int r, int c, double q[4]);
void shape_settle(Deck *d, Shape *s);         /* (as tall as its text, when it's one that grows; a table as its rows are) */
enum { DRAW_EDIT = 1 };
void slide_draw(Paper *p, Deck *d, const Slide *s, int page, int how);
void shape_draw(Paper *p, Deck *d, const Shape *s, int page, int how);
void pictures_forget(void);                   /* (those made to be drawn: a presentation's go with it) */
void paint_rect(Paper *p, Deck *d, const Paint *f, double x, double y, double w, double h);
#endif
