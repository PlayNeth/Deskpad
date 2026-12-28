/* A workbook: its sheets' cells in blocks of 256 down each column (an empty block isn't there), its formulas compiled
 * once for all the cells they were copied to, how cells look, what's to be worked out again when one changes, and what
 * was done, to be undone.
 *
 * A column is known by one number over all the sheets: the sheet's place (its slot, which never changes) << 14 | the
 * column. So a formula reading another sheet is no different from any other. */
#ifndef SHEET_BOOK_H
#define SHEET_BOOK_H
#include "../works/plot.h"

#include <stddef.h>
#include <stdint.h>

#define ROWS 1048576
#define COLS 16384
#define BLOCK 256
#define TABS_MAX 1024
#define GC(slot, col) ((slot) << 14 | (col))
#define SLOT(gc) ((gc) >> 14)
#define COL(gc) ((gc) & 16383)

enum { T_EMPTY, T_NUM, T_STR, T_BOOL, T_ERR };
enum { E_NULL = 1, E_DIV0, E_VALUE, E_REF, E_NAME, E_NUM, E_NA, E_CIRC, E_COUNT };

typedef struct { uint8_t t; uint32_t s; double d; } Val;       /* (s: a text's number in the pool, true or false, or which error) */
typedef struct { Val v; uint32_t f; uint16_t st; } Cell;       /* (f: its formula's number + 1; st: how it looks) */

typedef struct {
	double v[BLOCK];           /* (0 for all but numbers: a sum needs no other look) */
	uint8_t t[BLOCK];
	uint32_t *s;               /* (texts' numbers and errors, where there's any) */
	uint32_t *f;               /* (formulas' numbers + 1, where there's any) */
	uint16_t *st;              /* (how they look, where any isn't plain) */
	uint64_t dirty[4], wait[4];
	uint64_t off[4], old[4];   /* (off: a formula we don't know, whose value isn't what it'd be now; old: it, and all that reads it) */
	int nnum, nerr;
} Block;

/* how a cell looks */
enum { S_BOLD = 1, S_ITALIC = 2, S_UNDER = 4, S_STRIKE = 8, S_WRAP = 16, S_COLOR = 32, S_FILL = 64 };
enum { H_AUTO, H_LEFT, H_CENTER, H_RIGHT, H_JUSTIFY };
enum { V_BOTTOM, V_MIDDLE, V_TOP };
enum { B_LEFT, B_TOP, B_RIGHT, B_BOTTOM };
enum { L_NONE, L_THIN, L_MEDIUM, L_THICK, L_DASHED, L_DOTTED, L_DOUBLE };
/* what an .xlsx says of a look that isn't shown here: kept to be written back */
typedef struct {
	uint8_t indent, turn, shrink;   /* (turn: as it has it, degrees up to 180, or 255) */
	uint8_t under;             /* (which underline, when it isn't the plain one) */
	uint8_t slant, ways;       /* (the line from corner to corner, L_...; 1 upwards, 2 downwards) */
	uint8_t raised;            /* (its letters: 1 above the line, 2 below it) */
	uint8_t pattern;           /* (its fill's, when it isn't plain) */
	uint32_t scolor;           /* (that line's) */
} Unseen;
enum { PATTERNS = 19 };
/* where a look comes from, in an .xlsx: each of its colours when it isn't said by itself but as the theme's, say (which of the
   book's + 1: 0 it is), the theme's letters, and the cell style with a name. A colour that isn't that one any more: 0 */
enum { C_INK, C_FILL, C_BACK, C_SLANT, C_EDGE, C_OF = C_EDGE + 4 };   /* (C_BACK: a pattern's other one; C_EDGE + a side) */
typedef struct { uint16_t color[C_OF], named; uint8_t scheme, family; } Source;   /* (scheme: 1 the theme's letters for texts, 2 for titles; family: which kind of letters, as it numbers them) */
enum { AS_RGB, AS_THEME, AS_INDEXED, AS_AUTO, AS_NOTHING, AS_GRADIENT };
typedef struct { double tint; uint32_t rgb; int kind, n; } Color;   /* (rgb: what it comes to; n: which of the theme's, of the palette's, or of the gradients) */
/* a fill that goes from one colour to another. A look has the one it comes to on the whole, for all that can't draw it, and that's
   a Color that comes from this: another fill in its place, and it's gone */
typedef struct { double at; uint32_t rgb; uint16_t from; } Stop;   /* (at: 0 to 1; from: as a Source's) */
typedef struct {
	int path;                  /* (0: across, at an angle; 1: out from a box in it to its edges) */
	double turn, box[4];       /* (degrees, clockwise from left to right; the box: its B_LEFT... edges, 0 to 1 from the cell's left and top) */
	Stop *stop;
	int n;
	uint32_t id;               /* (no other has it, in any book) */
} Grad;
typedef struct {
	char font[48];             /* ("": the workbook's own) */
	uint16_t size;             /* (half points; 0: the workbook's own) */
	uint16_t flags, fmt;       /* (fmt: its number format's number) */
	uint8_t h, v, border[4];
	uint32_t color, fill, bcolor[4];
	Unseen kept;
	Source from;               /* (the last: those the same up to it look the same) */
} Style;
typedef struct { Style s; int without; } CellStyle;   /* (one with a name, its letters and their size always said. without: which of its parts it leaves alone, a bit each) */

/* ---- formulas ---- */

typedef struct { uint8_t op, fl; uint16_t n; int32_t a, b; double d; } Op;
/* text: what was typed, its references, functions, numbers and separators marked for writing in any language or place;
   opaque: one we don't know how to work out, kept as it was in its file, with the value it had (its places are followed) */
typedef struct { Op *code; int n; char *text; uint64_t hash; uint8_t opaque, always, array; } Formula;

enum { O_NUM, O_STR, O_REF, O_RANGE, O_RANGE2, O_NEG, O_PCT, O_ADD, O_SUB, O_MUL, O_DIV, O_POW, O_CAT, O_EQ, O_NE, O_LT, O_LE,
       O_GT, O_GE, O_CALL, O_JFALSE, O_JMP, O_BOOL, O_MISSING, O_POS, O_ERR };
/* (O_CALL: fl which function, n how many arguments, a its ranges are gone through cell by cell; b, SUMIF's with a third: how far back its first begins) */
/* (Op.fl: a row or column that stays when it's copied; all of a column, A:A, or of a row; Op.n: another sheet's slot + 1) */
enum { ABS_R = 1, ABS_C = 2, ALL_R = 4, ALL_C = 8, DEAD = 16 };   /* (DEAD: what it read is gone, #REF!) */

typedef struct { int col, r0, r1; uint32_t f; } Run;           /* the same formula down a column */
typedef struct { int lo, hi, max, run, kind, a, b; } Dep;      /* (rows read in this column; by which run, how) */
typedef struct { int c0, c1, lo, hi, run; } Wide;              /* (many columns at once: kept apart) */
typedef struct { Block **b; int nb; Dep *dep; int ndep, cdep; } Col;
typedef struct { int col, lo, hi; } Seg;
typedef struct { int r0, c0, r1, c1; } Rect;

/* a column's part in a filter: only these values as they're shown (and the empty ones, or not), or what it has to meet
   (">=5", "<>x*"), both or either */
typedef struct { int c; char **v; int n, blanks; char *want[2]; int either, odd; } FilterCol;   /* (odd: a kind only its file knows) */
enum { HID_HAND = 1, HID_FILTER = 2 };                         /* (why a row isn't shown) */

/* how a sheet's printed: points; the heads and feet as .xlsx has them (&P the page, &N how many, &D the date, &T the time,
   &F the file, &A the sheet) */
typedef struct {
	double w, h;               /* (upright, whichever way it's printed) */
	double left, right, top, bottom, head, foot;
	int across;                /* (landscape) */
	int scale, wide, tall;     /* (per cent; or as many pages at most, 0: as many as it takes) */
	int grid, heads, midh, midv, over;   /* (over: across first, then down) */
	int r0, r1, c0, c1;        /* (rows on top of every page, columns at its left: -1 none) */
	Rect area;                 /* (only these cells: r1 < r0, all of them) */
	char *text[6];             /* (left, middle and right of the head, then of the foot; NULL: nothing) */
} Page;

/* a chart, or a picture: over the cells, its corner in one of them (so many pixels in, at 100%), so it goes where they go */
typedef struct { int slot; Rect q; } Place;                    /* (slot -1: nowhere) */
typedef struct { Place name, cats, vals; char *text; uint32_t color; int as, pile, second; } Series;   /* (text: its name, when no cell has it; color: 0xff000000 | it, 0: the usual; the rest as a PlotSeries has them) */
/* a picture as its file has it, shared by all the copies there are of it (used more than once, copied, to be undone) */
typedef struct {
	uint8_t *data;
	size_t n;
	char kind[8], from[200];   /* ("png"; which part of a file it was read from) */
	int w, h, uses;            /* (its size in pixels at 96 to an inch: 0 when it isn't one we know) */
	uint32_t *px, *cut;        /* (unpacked when it's first drawn, pw x ph; and as it was last drawn cut, turned over or smaller, cw x ch) */
	int pw, ph, cw, ch, x0, y0, flip, by, bad;
} Pic;
typedef struct {
	int kind, stack, legend, points, joined, labels, grid, hide, filled, fixed;   /* (as a Plot has them, but labels: written or not) */
	double lim[LIMITS];
	int r, c, x, y, w, h;
	char *title, *xname, *yname, *zname;
	Series *s;
	int n;
	Pic *pic;                  /* (it's a picture, not a chart: only its place, its size and what's below are anything to it) */
	double crop[4], turn;      /* (what's cut off at its left, top, right and foot, parts of 1; turned so many degrees, clockwise) */
	int flip;                  /* (1 left for right, 2 upside down) */
	char *alt;                 /* (what it says to who can't see it) */
} Chart;

/* a table: a part of a sheet with a name, that formulas read by its columns' headings (tables.c) */
typedef struct { char *name; int calc; } TableCol;   /* (name: as its file had it, when its heading doesn't say; calc: the same formula all the way down) */
typedef struct {
	uint32_t id;               /* (which it is, whatever it's called) */
	char *name;
	Rect q;                    /* (all of it) */
	int head, total;           /* (it has a row of headings; one of totals) */
	int filter;                /* (its headings have arrows, though the sheet's filter is another's) */
	char style[40];            /* ("TableStyleMedium2"; "": none) */
	int first, last, rows, cols;   /* (its first and last column stand out; every other row, or column) */
	TableCol *col;
} Table;

/* a conditional format: cells that look otherwise while something's so (cond.c). A sheet's are in order, the first above the
   rest */
enum { CF_CELL, CF_FORMULA, CF_TEXT, CF_BLANK, CF_ERROR, CF_DATE, CF_TOP, CF_AVERAGE, CF_TWICE, CF_SCALE, CF_BAR, CF_ICONS };
enum { CO_BETWEEN, CO_OUTSIDE, CO_EQ, CO_NE, CO_GT, CO_LT, CO_GE, CO_LE };           /* (Cond.op: CF_CELL's) */
enum { CT_HAS, CT_HASNT, CT_BEGINS, CT_ENDS };                                        /* (CF_TEXT's) */
enum { CD_TODAY, CD_YESTERDAY, CD_TOMORROW, CD_LAST7, CD_THIS_WEEK, CD_LAST_WEEK, CD_NEXT_WEEK, CD_THIS_MONTH, CD_LAST_MONTH, CD_NEXT_MONTH, CD_KINDS };   /* (CF_DATE's) */
enum { CO_BOTTOM = 1, CO_PERCENT = 2, CO_BELOW = 1, CO_EVEN = 2 };                    /* (CF_TOP's, CF_AVERAGE's: with it; for BLANK, ERROR and TWICE 1 is the other way round) */
enum { MK_MIN, MK_MAX, MK_NUM, MK_PERCENT, MK_PERCENTILE, MK_FORMULA, MK_AUTO_MIN, MK_AUTO_MAX };
enum { HAS_FMT = 128, HAS_EDGE = 256 };                                               /* (Cond.has: S_... what its look says; HAS_EDGE << a side) */
typedef struct { int kind, above; double v; uint32_t f; } Mark;                       /* (a place among the values; above: from past it; f: a formula says) */
typedef struct {
	Rect *q;                   /* (where) */
	int nq;
	int kind, op, n, stop;     /* (n: how many are on top; how many deviations; stop: those after it don't count) */
	uint32_t f[2];             /* (its formulas' numbers + 1) */
	char *text;                /* (CF_TEXT's, when it's plain) */
	unsigned has;
	Style look;
	Mark mark[5];              /* (a scale's, a bar's, icons') */
	int nmark, hide;           /* (hide: the value itself isn't shown) */
	uint32_t color[3];         /* (a scale's; a bar's: its own, below 0, the line between) */
	int smooth, axis, lo, hi;  /* (a bar: paler to its end; its axis: 0 none, 1 where 0 is, 2 in the middle; its least and most, per cent of the cell) */
	int icons, back;           /* (which set of icons; the other way round) */
	signed char own[5][2];     /* (each its own: set + 1 and which; set -1: none) */
	struct Found *found;       /* (what's been worked out of its cells) */
} Cond;

/* a part of an .xlsx, written back as it was: where it was, and what [Content_Types].xml says it is. A pivot table's: written
   while something needs it (need: the numbers + 1 of those it needs itself; cache: a cache's own number, seen: 1 when all of it's here,
   -1 when it isn't) */
typedef struct { char *name, *type; uint8_t *data; size_t n; int pivot, on, need[2], cache, seen; } Keep;
/* where a pivot table is, or what one's cache was read from (source): its part's number + 1, its cells now and in the file, and what
   was in them (says). known: it's been worked out here, so what it shows is what its cache comes to */
typedef struct { int part, source, renamed, on, known; Rect q, first; uint64_t says; } Pivot;

typedef struct Tab {
	char *name;
	Col *col;
	int ncol;
	int maxrow, maxcol;        /* (as far as anything's been put: -1 none) */
	uint16_t *cw;              /* columns' widths in pixels at 100% (0: the usual), and COL_HID when it isn't shown; ncw of them */
	int ncw;
	uint16_t *rh;              /* rows' heights */
	int nrh;
	uint16_t *cst;             /* (how a column's empty cells look, ncst of them) */
	int ncst;
	Rect *merge;
	int nmerge;
	uint16_t *hid;             /* rows not shown: HID_... */
	int nhid;
	Rect filter;               /* what's filtered, its headings on top (filtered: there's one) */
	int filtered, nfc;
	FilterCol *fc;             /* (the columns that leave something out) */
	Page page;
	Chart *chart;
	int nchart;
	Table *table;
	int ntable;
	Cond *cond;
	int ncond;
	Pivot *pivot;              /* (kept from an .xlsx as they are: pivotfile.c; refreshed: pivot.c) */
	int npivot;
	int frow, fcol;            /* rows and columns kept in sight */
	uint32_t color;            /* the tab's (0: none; else 0xff000000 | it) */
	int hidden, nogrid;
	int defw, defh;            /* (the usual width and height, pixels; 0: ours) */
	/* (where one was in it: not part of the document) */
	int r, c, ar, ac, top, left;
} Tab;

typedef struct Undo Undo;
typedef struct Book {
	Tab *tab[TABS_MAX];        /* (by slot; NULL: gone) */
	int nslot, order[TABS_MAX], ntab;
	Formula *f; uint32_t nf, cf, *fslot, nfslot;
	char **str; uint32_t *slen, ns, cs, *sslot, nsslot;
	uint32_t *fold; double *read; uint32_t nfold;   /* (of each text, once it's asked: its small letters' number + 1; the number it can be read as, NAN none, INFINITY not looked at) */
	Style *style; int nstyle, cstyle;
	uint16_t *stslot; uint32_t nstslot;   /* (which style each hash has: 0 none) */
	char **fmt; int nfmt, cfmt;
	char font[48]; int size;   /* (its own: half points) */
	uint32_t tables;           /* (the last table's id) */
	Color *color; int ncolor, ccolor;   /* (those its looks say in another way than by themselves) */
	Grad *grad; int ngrad, cgrad;   /* (those its fills have) */
	uint32_t *palette;         /* (its file's own 64 colours that go by number, when it has them) */
	CellStyle *named; int nnamed;  /* (its file's cell styles) */
	char *names; int nnames;   /* (what they're called: its file's own elements, and how many) */
	uint32_t theme[12];        /* (its file's colours: dark and light, twice, and the six others; what tables' styles are made of) */
	struct { char *name, *def; int tab; } *name;
	int nname;                 /* (tab: the only sheet it's for, or -1) */
	Run *run; int nrun, crun;
	Wide *wide; int nwide, cwide;
	Seg *seg; int nseg, cseg;
	uint64_t *stack, circle; size_t nstack, cstack;   /* (circle: the cell found waiting for itself) */
	int stale, loading;        /* (formulas put in since what reads what was worked out; a file being read) */
	int hid_changed;           /* (rows hidden or shown since: SUBTOTAL's to be worked out) */
	long worked;
	uint64_t *check; int ncheck, ccheck;   /* (formulas we don't know, to be looked at once the rest's worked out: what they read may have changed) */
	uint64_t *right; uint32_t nright, nrslot;   /* (what they read and what they came to, as their file had it, hashed: 0 none) */
	long reading;              /* (another with every look at them) */
	int fresh, some_old;       /* (just read from its file: what it has goes together; any out of date) */
	Undo *undo, *redo, *now;
	int nundo, depth;
	long id, serial, saved, base;   /* (which book this is; another with every change; the change last saved, and the one its undoing goes back to) */
	int other;                 /* (changed too by what isn't undone) */
	double date1904;           /* (days to add to its dates: 1462 where they count from 1904) */
	unsigned lost;             /* (what its file had that we don't keep: LOST_...) */
	uint64_t seed;
	Keep *keep; int nkeep;     /* (what of its file is written back as it was) */
	char *old_fmt, *old_dxf;   /* (the number formats and the looks its pivot tables ask for by number, as its file has them) */
	int nold_fmt, nold_dxf, fmt0;   /* (how many; the first number that's free for ours) */
	int active;                /* (the sheet in sight: its slot) */
	char csv_sep; uint8_t csv_bom;   /* (how its .csv was) */
} Book;
enum { LOST_CHART = 1, LOST_COND = 2, LOST_VALID = 4, LOST_NOTE = 8, LOST_PICTURE = 16, LOST_PIVOT = 32, LOST_FORMULA = 64, LOST_MACRO = 128,
       LOST_LINK = 4096, LOST_TABLE = 8192, LOST_PROTECT = 16384, LOST_GROUP = 32768, LOST_LETTERS = 65536, LOST_ROWS = 131072, LOST_SHAPE = 262144 };

Book *book_new(void);          /* (no sheets yet) */
void book_free(Book *b);
void book_put_off(Book *b, int gc, int r);       /* (its value was out of date already, says its file) */
int book_old(const Book *b, int gc, int r);      /* its value isn't what it'd be now: 1, it's a formula we don't know; 2, it reads one's */
int book_changed(const Book *b);   /* (since it was saved) */
void book_saved(Book *b);
void book_touched(Book *b);    /* (changed in a way that can't be undone) */
int book_add_tab(Book *b, const char *name, int at);   /* its slot; -1: no room */
int book_find_tab(const Book *b, const char *name, size_t n);   /* its slot, or -1 (case not counting) */
void book_recalc(Book *b);     /* what changes since the last time touch */
void book_recalc_all(Book *b);

uint32_t book_intern(Book *b, const char *t, size_t n);
uint16_t book_style(Book *b, const Style *s);
void style_tidy(const Book *b, Style *s);              /* (what isn't anything to it: 0, for them to be compared byte for byte) */
int looks_same(const Book *b, uint16_t s, uint16_t t);
uint16_t book_color(Book *b, Color c);                  /* (its number + 1; 0: there's no room for more) */
uint16_t book_grad(Book *b, Grad g);                    /* (a Color's number + 1, for a fill: its stops are the book's now, or let go. 0: there's no room for more) */
const Grad *style_grad(const Book *b, const Style *s);  /* (NULL: its fill isn't one) */
uint16_t book_fmt(Book *b, const char *code);
Cell book_get(const Book *b, int gc, int r);
Val book_val(const Book *b, int gc, int r);
/* put there straight: for files being read (no undo) */
void book_put_val(Book *b, int gc, int r, Val v);
void book_put_formula(Book *b, int gc, int r, uint32_t f);
void book_put_style(Book *b, int gc, int r, uint16_t st);
Val val_str(Book *b, const char *t, size_t n);
Val val_num(double d);
Val val_err(uint32_t e);
Val val_bool(int v);

/* ---- changes that can be undone: between edit_begin and edit_end ---- */
void edit_begin(Book *b, const char *what);
void edit_end(Book *b);
void edit_cell(Book *b, int gc, int r, Cell c);
void edit_value(Book *b, int gc, int r, Val v);          /* (its look kept) */
void edit_style(Book *b, int gc, int r, uint16_t st);
void edit_width(Book *b, int slot, int col, int w);
void edit_height(Book *b, int slot, int row, int h);
void edit_column_style(Book *b, int slot, int col, uint16_t st);   /* (its empty cells': those with something, each by edit_style) */
void edit_name(Book *b, int i, const char *def);
int name_at(const Book *b, int i);                       /* (the column a name's places are counted from) */
int64_t *names_read(Book *b);                            /* (each of them as a formula; malloc'd) */
void edit_hidden(Book *b, int slot);   /* (the rows shown, or the filter, about to be changed: kept as they are) */
void edit_tab(Book *b, int slot);    /* (a sheet as a whole about to be changed: kept as it is) */
void edit_tab_looks(Book *b, int slot, const char *name, uint32_t color, int hidden);
int edit_add_tab(Book *b, const char *name, int at, int like);   /* (its slot; like: a copy of that one, or -1) */
void edit_remove_tab(Book *b, int slot);
void filter_run(Book *b, int slot);  /* which rows its filter leaves (within edit_hidden, or a file being read) */
FilterCol *filter_col(Tab *t, int c, int make);         /* (its column's part; NULL: it has none) */
void filter_col_clear(Tab *t, int c);
void filter_col_value(FilterCol *k, const char *text, size_t n);
void filter_loaded(Book *b, int slot);                  /* (what's odd in it, as the values it left) */
void hide_row(Tab *t, int r, int why, int on);
static inline int row_hidden(const Tab *t, int r) { return r < t->nhid ? t->hid[r] : 0; }
enum { COL_HID = 0x8000 };
static inline int col_hidden(const Tab *t, int c) { return c < t->ncw && t->cw[c] & COL_HID; }
static inline int col_own(const Tab *t, int c) { return c < t->ncw ? t->cw[c] & ~COL_HID : 0; }   /* (its width, shown or not; 0: the usual) */
void edit_charts(Book *b, int slot); /* (its charts, about to be changed) */
void edit_tables(Book *b, int slot); /* (its tables) */
void edit_conds(Book *b, int slot);  /* (its conditional formats) */
Chart *chart_add(Tab *t);            /* (an empty one, on top) */
void chart_drop(Tab *t, int i);
Series *series_add(Chart *c);
void chart_free(Chart *c);           /* (what it has, not itself) */
Chart chart_copy(const Chart *c);
void pic_let_go(Pic *p);             /* (one less has it) */
void edit_pivots(Book *b, int slot);  /* (its pivot tables) */
void edit_keep(Book *b, int i, void *data, size_t n);    /* (a part that's kept has this in it now: its own from here) */
void edit_page(Book *b, int slot);   /* (how it's printed, about to be changed) */
void page_text(Page *p, int i, const char *t, size_t n);
void page_head(Page *p, int foot, const char *t);        /* (all of one, "&L...&C...&R...") */
void page_usual(double *w, double *h);                   /* (the country's paper) */
void edit_order(Book *b);            /* (the sheets' order, and which there are) */
/* rows or columns put in or taken out, everything that reads them following */
typedef struct { int at, n, before; } Cut;             /* (n of them out from at on, so many out before those) */
typedef struct { int rows, at, n; Cut *cut; int ncut; } Moves;   /* (n put in at at; or the cuts, in order) */
enum { AS_ONE, AS_FIRST, AS_LAST };
int moved(const Moves *m, int x, int as);              /* (where x goes. It's out: -1; or, a range's first or last, the next that's left within it; its last no further than the sheet's end) */
void edit_insert(Book *b, int slot, int rows, int at, int n);   /* (n < 0: taken out) */
void edit_remove(Book *b, int slot, int rows, Cut *cut, int ncut);
void places_moved(Book *b, int slot, Rect q, int dr, int dc, int to);   /* (cells cut from there put elsewhere: what names and charts say of them follows) */
void edit_merges(Book *b, int slot, Rect q, const Rect *v, int n);      /* (joined cells within q: these now, and none of those it had) */
int over_end(const Book *b, int slot, int rows, int at, int n);         /* (n rows, or columns, put in there would push something off the sheet) */
int book_undo(Book *b, int redo, int *slot, Rect *where);       /* (1: something was; where, to be shown) */
const char *book_undo_name(const Book *b, int redo, int back);  /* (NULL: there aren't that many) */

/* ---- tables.c ---- */
enum { PART_HEAD = 1, PART_DATA = 2, PART_TOTAL = 4, PART_ALL = 7, PART_ROW = 8, PART_COLS = 16 };   /* (which of its rows; COLS: only c0 to c1) */
typedef struct { uint32_t id; int c0, c1, rows; } Part;   /* (what of a table a formula reads) */
double part_code(const Part *p);                         /* (in one number, never 0: Op.d of its place) */
Part part_of(double d);
Table *table_by_id(const Book *b, uint32_t id, int *slot);
Table *table_named(const Book *b, const char *name, size_t n, int *slot);
Table *table_in(const Tab *t, int r, int c);             /* (the one that cell's in, or NULL) */
Table *table_add(Book *b, int slot, const char *name, Rect q);
void table_free(Table *t);                               /* (what it has, not itself) */
void tables_copy(Tab *n, const Tab *t);
void tables_shift(Tab *t, const Moves *m);
void table_col(const Book *b, int slot, const Table *t, int i, char *out, size_t n);   /* (what its i-th column's called) */
int table_col_named(const Book *b, int slot, const Table *t, const char *name);
int part_place(const Table *t, const Part *p, Rect *q);  /* (0: it hasn't that) */
int table_moved(const Moves *m, const Table *t, Table *n);   /* (where it'll be, and what of it is left; 0: nothing) */
int part_moved(const Moves *m, const Table *t, const Table *n, Part *p);
int part_parse(const Book *b, int slot, const Table *t, const char **at, Part *p);   /* (after its name, "[[#Totals],[Price]]"; 0: it isn't one) */
void part_text(const Book *b, int slot, const Table *t, const Part *p, int own, int local, char *out, size_t n);   /* (own: written in a cell of it) */
Table *table_filtered(const Tab *t);                     /* (the one the sheet's filter is, or NULL) */
int filter_in_table(const Tab *t);                       /* (or it goes over some of one: a file can't have that) */
char *table_name_new(const Book *b, const Tab *also, const char *like);

/* ---- looks.c ---- */
uint32_t color_tint(uint32_t c, double t);               /* (its lightness changed: -1 black, 1 white) */
/* so many pixels of a cell, w x h of them, from x0, y0 of it on: each 0xff000000 | its colour */
void grad_paint(const Grad *g, double w, double h, int x0, int y0, int pw, int ph, uint32_t *px);
uint32_t grad_middle(const Grad *g);                     /* (what it comes to on the whole) */
const Style *look_at(const Book *b, int gc, int r, uint16_t st, Style *out);   /* (how a cell of that look looks where it is: in out, or its own) */

/* ---- cond.c ---- */
/* what a cell's conditional formats give it: what of its look they say, and a bar or an icon beside the value */
typedef struct {
	unsigned has;
	Style s;
	const Cond *bar, *icons;
	double from, to, zero;     /* (the bar: parts of the cell's width; zero: where its axis is, -1 none) */
	int set, icon, hide;       /* (which icon, of which set: -1 none) */
} CondLook;
enum { ICON_SETS = 20 };
extern const struct IconSet { const char *name; int n; } icon_sets[ICON_SETS];   /* (as files call them, lowest first) */
extern long cells_stamp;                                 /* (another with every change to any cell, or to what's here) */
const CondLook *cond_look(const Book *b, int gc, int r); /* (NULL: nothing. Good until the next change) */
Cond *cond_add(Tab *t, int at);                          /* (an empty one; at: before that one, -1 the last) */
void cond_free(Cond *c);                                 /* (what it has, not itself) */
Cond cond_copy(const Cond *c);
void conds_copy(Tab *n, const Tab *t);
void conds_drop(Tab *t);                                 /* (all of them) */
void cond_corner(const Cond *c, int *r, int *col);       /* (the cell its formulas are written for) */
void cond_cut(Cond *c, Rect q);                          /* (not there any more) */
void cond_join(Cond *c, Rect q);                         /* (there too) */
void conds_tidy(Tab *t);                                 /* (those that are nowhere now: gone) */
void conds_shift(Book *b, int slot, const Moves *m);     /* (rows or columns put in or taken out there) */
int cond_alike(const Cond *a, const Cond *b);            /* (the same, wherever they are) */
void conds_paste(Book *b, const Tab *was, Rect q, int slot, Rect to, int turned);   /* (as those cells have them, of a sheet that had was's. Within edit_begin) */
int conds_clear(Book *b, int slot, Rect q);              /* (none there; 0: there weren't any) */
void conds_moved(Book *b, int slot, Rect q, int dr, int dc, int to);   /* (cells that rules read have moved: they go on reading them) */
char *cond_says(const Cond *c);                          /* (a formula that comes to the same, for its corner cell written as %s; NULL: it has none. malloc'd) */
int cond_formula(Book *b, Cond *c, int slot, int i, const char *text, int dialect);   /* (0: it isn't one) */
void cond_set_says(Book *b, Cond *c, int slot);          /* (its formula made from what it is) */
int cond_elsewhere(const Book *b, const Cond *c, int slot);   /* (it reads another sheet) */

/* ---- eval.c ---- */
int val_compare(const Book *b, Val x, Val y);            /* (as < and > have it) */
double months_on(double day, double n, int end);         /* (a day so many months on, or that month's last one) */
int letter_at(const char *s, const char *end, int *cp);  /* (the letter there, out of UTF-8: how many bytes it has) */
uint32_t val_folded(Book *b, uint32_t s);                /* (a text's number, the same for those only their capitals tell apart) */

/* ---- formula.c ---- */
enum { D_LOCAL, D_XLSX, D_ODF, D_ARRAY = 8 };     /* how it's written: as the user does; as .xlsx and .ods files do */
int64_t formula_compile(Book *b, const char *text, int r, int gc, int dialect);   /* (without its =; -1: it isn't one) */
enum { OPAQUE_XLSX = 2, OPAQUE_ODF };             /* (Formula.opaque: one that can't even be read, written as those files do; 1: it only has names we don't know) */
int64_t formula_opaque(Book *b, const char *text, int r, int gc, int dialect);
int formula_mark(char c);                         /* (in a Formula's text: a place, a function or another part, by the two letters after it) */
char *formula_text(const Book *b, uint32_t f, int r, int gc, int dialect);        /* (malloc'd, without its =) */
int64_t formula_shift(Book *b, uint32_t f, int r, int gc, int nr, int ngc, int slot, const Moves *m);
uint64_t formula_reads(Book *b, const Formula *f, int r, int gc);   /* (what the places in it have now, hashed) */
Val formula_eval(Book *b, const Formula *f, int r, int gc, int *need);   /* (need: it waits for others, put on the stack) */
int val_meets(Book *b, Val v, const char *want);         /* (">5", "<>x", "text*": as SUMIF has it) */
int formula_subtotals(const Formula *f);                 /* (it has SUBTOTAL: what's hidden counts) */
int place_parse(Book *b, const char *t, int gc, int dialect, int *slot, Rect *q);   /* ("A1:D9", "2:3", another sheet's: where; 0: it isn't a place) */
int formula_error_at(void);          /* (where the last one that didn't compile went wrong: bytes in) */
void book_need(Book *b, int r, int gc);
char *sheet_written(const char *name);    /* (a sheet's name as a formula has it: 'A sheet'. malloc'd) */
int cell_name(char *out, size_t n, int r, int c);        /* "B7" */
int cell_parse(const char *s, int *r, int *c);           /* (how many bytes it took; 0: it isn't one) */
const char *error_text(uint32_t e, int local);           /* ("#N/A"; local: as the user's language has it) */
const char *bool_text(int v, int local);
typedef struct { const char *name, *pt, *sig; int id; uint8_t lo, group, flags; int hi; } Fn;
extern const Fn functions[];
extern const int nfunctions;
const char *fn_name(int i, int dialect);
int fn_find(const char *name, size_t n);                 /* (in either language, accents or not; -1) */
int fn_folded(const char *s, size_t n, char *out, size_t max);   /* (capitals, no accents: for finding one as it's typed) */
/* cells moved (cut and pasted): what reads them goes on reading them */
int64_t formula_copied(Book *b, uint32_t f, const Tab *from, const Tab *to, int slot);   /* (on a sheet's copy: its tables, not the others) */
int64_t formula_move(Book *b, uint32_t f, int r, int gc, int nr, int ngc, int slot, Rect from, int dr, int dc, int to);

/* ---- numfmt.c ---- */
/* a value as a format has it, for show; color: 0xff000000 | the format's own, else 0. How many bytes */
int fmt_value(const Book *b, Val v, const char *fmt, char *out, size_t n, uint32_t *color);
int fmt_general(double d, char *out, size_t n, char dec, int digits);
int fmt_is_date(const char *fmt);    /* 1: a date, 2: a time, 3: both */
/* what's typed, as a value: a number, a date, a percentage, TRUE; fmt: the format it asks for, "" none. 0: it's text */
int parse_typed(Book *b, const char *s, Val *v, char *fmt, size_t n);
void date_parts(double d, int *y, int *m, int *day, int *hh, int *mm, int *ss);
double date_make(int y, int m, int d);
char loc_dec(void);
void loc_use(const char *dec);        /* (numbers with this instead for a while; NULL: the user's again) */
int loc_pt(void);
char loc_sep(void);                  /* (between a function's arguments) */
const char *loc_date(void);          /* ("dd/mm/yyyy") */
const char *loc_money(void);         /* (the user's currency, as a format: "[$R$-416] #,##0.00") */

static inline Block *block_at(const Book *b, int r, int gc)
{
	const Tab *t = gc >= 0 && SLOT(gc) < b->nslot ? b->tab[SLOT(gc)] : NULL;
	int c = COL(gc);
	return t && c < t->ncol && r >= 0 && (r >> 8) < t->col[c].nb ? t->col[c].b[r >> 8] : NULL;
}
#endif
