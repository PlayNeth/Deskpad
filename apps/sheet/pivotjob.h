/* What working pivot tables out again is made of. pivot.c: all of it, a step after another; pivottree.c: a part of the file as
 * a tree, and the memory it all has; pivotin.c: the parts and the source read; pivotsum.c: worked out, and in what lines;
 * pivotcells.c: the cells that come of it; pivotout.c: the parts written. */
#ifndef SHEET_PIVOTJOB_H
#define SHEET_PIVOTJOB_H
#include "../../common/i18n.h"
#include "files.h"

typedef struct Chunk { struct Chunk *next; size_t n, cap; } Chunk;
typedef struct { Chunk *c; } Heap;

#define MORE(h, p, n) ((p) = more(h, p, (size_t)(n), sizeof *(p)))

typedef struct Attr { struct Attr *next; const char *k, *v; } Attr;
typedef struct Node {
	const char *name;          /* (NULL: it's text) */
	const char *text;          /* (or what's in it, ready to be written, instead of kid) */
	size_t ntext;
	Attr *at;
	struct Node *kid, *last, *next;
} Node;

enum { DEEP = 64 };

enum { KD_NONE, KD_NUM, KD_DATE, KD_STR, KD_BOOL, KD_ERR };
typedef struct { uint8_t kind; Val v; } Thing;               /* (a value as a cache has it) */

enum { FN_SUM, FN_COUNT, FN_AVG, FN_MAX, FN_MIN, FN_PROD, FN_NUMS, FN_SD, FN_SDP, FN_VAR, FN_VARP, FNS, FN_OWN = FNS, FN_BAD };
typedef struct { const char *data, *item, *label; } FnWord;   /* (as a data field says it; as an item, or a line, does; and in a subtotal's label) */

typedef struct {
	Node *n;                   /* (its cacheField) */
	const char *name;
	Thing *v;                  /* (its items: those the file has, then those that are new) */
	uint64_t *key;
	int nv, nold;
	int *slot; uint32_t nslot; /* (which item a value is) */
	int col;                   /* (its column in the source, -1: gone) */
	int listed;                /* (its values are written as items' numbers) */
	int wanted, summed;        /* (a table has it on an axis, or filters by it; or works out its values) */
	int *was, *now;            /* (each row's item) */
	Val *was_v, *now_v;        /* (each row's value) */
	uint8_t *here;             /* (the items there are now) */
	uint16_t day_fmt;          /* (the number format its dates have) */
} CacheField;

typedef struct { int x, hid, shut; const char *cap; Node *n; } Item;   /* (x: which of its field's) */
typedef struct {
	Node *n;
	int axis;                  /* (AX_...) */
	Item *it; int nit;
	int *place, nplace;        /* (where each of the cache's items is among those) */
	int fn[FNS + 1], nfn;      /* (its subtotals) */
	int compact, outline, top, gap, fill, every, sort, by, some_hid, new_shown;
} Field;
enum { AX_NONE, AX_ROW, AX_COL, AX_PAGE };
enum { VALUES = -2 };

typedef struct { int n, fld[DEEP], p, col[DEEP]; } Axis;      /* (its fields; p: which of them is the values', -1 none; col: the column each has its labels in) */
typedef struct { int fld, fn; const char *name; } Data;
typedef struct { int fld, x; Node *n; } Chosen;               /* (a page field, and the item chosen: -1 all) */

typedef struct { int up, x, lv, n, first; uint64_t h; } Branch;
typedef struct { Branch *v; int n, *slot; uint32_t nslot; int *kid; } Tree;   /* (the items there are on an axis, within one another; 0: all of it) */
typedef struct { uint32_t n, all, err; double lo, hi; long double sum, prod, m2; } Tally;
typedef struct { Tree t[2]; uint64_t *key; Tally *v; int n, nd, spread, prod; int *slot; uint32_t nslot; } Sums;   /* (t: rows, columns; v: nd of them for each pair of branches) */

/* one of the table's lines, a row or a column. from: the first level whose label it has; dep: how many levels it's in;
   d: which data field, -1 when it's not for one alone; vals: it has values */
typedef struct { uint8_t t, fn, vals, from, dep; int d, b; uint64_t key; } Line;
enum { L_ITEM, L_SUB, L_GRAND, L_BLANK };
typedef struct { Line *v; int n; } Lines;

typedef struct {
	int slot, at, part;        /* (its sheet; which of that's pivot tables; its part) */
	Node *n;
	const char *name;
	Field *f;
	Axis ax[2];                /* (rows, columns) */
	Data *data; int nd;
	Chosen *page; int npage;
	Rect q, to;                /* (its cells now, and as they'll be) */
	int head, labels;          /* (rows on top, columns at the left, that aren't values) */
	int flat, bare[2], fresh;  /* (flat: no field's outlined, whatever it says; bare: nor has it a total at an axis' end; fresh: what it shows isn't known to be from the cache) */
	Lines was[2], now[2];
	Sums old, sums;
	int *like[2];              /* (for each new line the old one it's to look like, -1 none) */
	Val none;                  /* (what's in a cell without values) */
	const char *error;
	char *blank, *total[2], *sub[FN_OWN + 1][2][2];   /* (its words, before and after an item's name; [1]: where a data field's name comes after them) */
	int typed;                 /* (numbers among its labels are texts) */
	uint16_t look[2][DEEP][2]; /* (the looks of each level's labels; [1]: of those that are dates) */
	int over;                  /* (it grows over cells with something in them) */
	Val *cell; uint16_t *st; uint8_t *mine;   /* (its new cells; mine: 0 those that stay as they are) */
	Text out;
} Shown;

typedef struct {
	Book *b;
	Heap h;
	const char *msg;
	char arg[200];
	int part;                  /* (the cache's) */
	Node *n;
	CacheField *f; int nf;
	Shown *t; int nt;
	int slot; Rect src;        /* (the source) */
	int nwas, nnow, proved;
	int formulas;              /* (the source has some) */
	int moved, *to, nto;       /* (its columns have: where each of the file's fields has gone) */
	Text def, recs;
} Job;

#define BROKEN N_("Its part of the file is damaged.")
#define ODDLY N_("It's laid out in a way Deskpad Sheet doesn't know.")
#define UNPROVED N_("What it shows now can't be worked out in the same way.")
#define TOO_BIG N_("It's too big.")

typedef struct { uint8_t *of; int n; } Days;   /* (which looks are a date's: 1 not, 2 so) */

typedef struct { uint64_t key; int at; } Key;

/* ---- pivot.c ---- */
int no(Job *j, const char *msg, const char *arg);

/* ---- pivottree.c ---- */
void *take(Heap *h, size_t n);   /* (zeros) */
void heap_free(Heap *h);
void *more(Heap *h, void *p, size_t n, size_t size);   /* (room for one more than the n it has: twice as many, each time they're full) */
char *kept_text(Heap *h, const char *s, size_t n);
Node *node(Heap *h, Node *in, const char *name);
void set(Heap *h, Node *n, const char *k, const char *v);   /* (v NULL: it goes) */
void set_num(Heap *h, Node *n, const char *k, long v);
const char *get(const Node *n, const char *k);
int get_num(const Node *n, const char *k, int none);
int get_on(const Node *n, const char *k, int none);
int is(const Node *n, const char *name);
Node *kid(const Node *n, const char *name);
Node *tree(Heap *h, const Keep *f, const char *name);   /* (NULL: it's broken) */
void add(Text *t, const char *s);
void put_node(Text *o, const Node *n);
void add_num(Text *t, unsigned v);   /* (hundreds of thousands of them: text_printf would take most of the time) */

/* ---- pivotin.c ---- */
uint64_t mix(uint64_t h, uint64_t v);
void day_out(const Book *b, double d, char *out, size_t n);
void thing_out(const Book *b, Text *o, const Thing *t);
int fields_in(Job *j);
int columns_of(Shown *t);
int shown_in(Job *j, Shown *t);
int records_in(Job *j, const Keep *k);
int source_find(Job *j);
const char *field_said(const Node *n);   /* (what of it is a field's place; NULL: nothing) */
int source_fields(Job *j);
Thing thing_at(Job *j, Days *d, int c, int r);
int source_read(Job *j);

/* ---- pivotsum.c ---- */
extern const FnWord fns[FNS];
int work_out(Job *j, Shown *t, Sums *s, int old);
void path_of(const Axis *x, const Tree *t, const Line *l, int *out);
int lay(Job *j, const Shown *t, Sums *s, int a, Lines *to);
Key *keys(Job *j, const Lines *l);
Val value_at(Job *j, const Shown *t, Sums *s, const Line *r, const Line *c);
int prove(Job *j, Shown *t);

/* ---- pivotcells.c ---- */
void learn(Job *j, Shown *t);
void items_now(Job *j, Shown *t, int i);
int ready(Job *j, Shown *t);   /* (what of it would come out otherwise in Excel, now that it's known what's in the source) */
int every_shown(Job *j, const Shown *t, const Sums *s);
int cells_of(Job *j, Shown *t);
int meet(Rect a, Rect b);
int within(Rect a, int r, int c);
int fits(Job *j, Shown *t);

/* ---- pivotout.c ---- */
void table_out(Job *j, Shown *t, int nf);   /* (nf: how many fields it had) */
void cache_out(Job *j);

#endif
