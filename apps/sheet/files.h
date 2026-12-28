/* Workbooks read and written: .ods, .xlsx and .csv. Each 0 when it went well. A file being saved is written whole beside
 * the old one and only then takes its place. */
#ifndef SHEET_FILES_H
#define SHEET_FILES_H
#include "book.h"
#include "../../common/xml.h"
#include "../../common/zip.h"

enum { FILE_ODS, FILE_XLSX, FILE_CSV, FILE_KINDS };
int file_kind(const char *path);                          /* (by what's in it, else its name) */
Book *file_load(const char *path, int *kind);             /* (NULL: it couldn't be) */
int file_save(Book *b, const char *path, int kind);
unsigned file_loses(const Book *b, int kind);             /* what saving it so would leave out: LOST_..., and LOSE_... */
enum { LOSE_SHEETS = 256, LOSE_LOOK = 512, LOSE_FORMULAS = 1024 };

int xlsx_load(Book *b, const char *path);
int xlsx_save(Book *b, const char *path, int macros);     /* (macros: as an .xlsm, which Excel only opens when it says it's one) */
int ods_load(Book *b, const char *path);
int ods_save(Book *b, const char *path);
int csv_load(Book *b, const char *path);
int csv_save(Book *b, const char *path, int slot);

/* text gathered */
typedef struct { char *p; size_t n, cap; } Text;
/* room for one more in a list that grows (v: its n things, c: how many it has room for) */
#define PUSH(v, n, c) do { if ((n) == (c) && !((v) = realloc((v), (size_t)((c) = (c) ? (c) * 2 : 32) * sizeof *(v)))) abort(); } while (0)
void text_add(Text *t, const char *s, size_t n);
void text_printf(Text *t, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void text_xml(Text *t, const char *s, size_t n);          /* (as XML has it, in an attribute too) */
/* an .xlsx's parts name others by an id, and a part of its own for each says which those are */
typedef struct { char id[64], to[256]; int kind; } Rel;   /* (to: from the top of the file; "" when it's outside) */
enum { REL_OTHER, REL_PIVOT, REL_CACHE, REL_RECORDS, REL_TABLE, REL_THEME, REL_IMAGE, REL_OUTSIDE };   /* (OUTSIDE: another file, or an address) */
void rels_name(const char *part, char *out, size_t n);
int rels_of(const Zip *z, const char *part, Rel **out);   /* (how many; free them) */
Text part_whole(const Zip *z, const char *name);          /* (one of a file's parts; p NULL: it isn't there, or it's empty) */
const char *text_of(const Text *t);                       /* ("" when there's none yet) */
char *num_text(double d, char *out, size_t n);            /* (as short as says it exactly) */
double date_of(const char *a);                            /* (2026-12-22, with T10:30:00 or not; 0: it isn't one) */
uint32_t error_in(const char *t);                         /* ("#N/A": which) */
/* texts as an .xlsx has them: what XML can't have, or wouldn't keep, by its number (_x000D_), and what only looks like that with its _
   by its own (_x005F_) */
size_t xtext_in(char *s, size_t n);                       /* (made what it stands for, in place: how long it is then) */
void xtext_out(ZipOut *z, const char *s, size_t n, int attr);   /* (attr: within a tag, where a line's end isn't kept either) */
char *xname_in(const char *s);                            /* (a copy; malloc'd) */
double attr_num(const Xml *x, const char *k, double none);
int attr_on(const Xml *x, const char *k, int none);       /* ("1" or "true") */
double between(double v, double a, double z);              /* (v, or the nearer of them; a when it isn't a number) */

/* formulas that couldn't be made yet (a sheet or a name further on in the file): tried again at its end */
typedef struct { struct { char *t; int gc, r, array; } *v; int n, cap; } Later;
void formula_in(Book *b, Later *l, const char *t, int gc, int r, int dialect, int array);
void formula_later(Book *b, Later *l, int dialect);

/* what a filter's column has to meet, as the user's language has its numbers, from a file's, and back */
void file_want(Book *b, char *out, size_t n, const char *op, const char *v);
void file_wanted(const Book *b, char *out, size_t n, const char *v);

/* charts, in either (chartfile.c). The readers: -1 there's none there, 1 one that's shown as another kind */
#define USUAL_W 84   /* (a column's width, a row's height, when nothing says) */
#define USUAL_H 19
int formula_kept(const Formula *f, int kind);             /* (it can be written in this kind of file: else only its result) */
int px_across(const Tab *t, int c);
int px_down(const Tab *t, int r);
void drawing_in_xlsx(Book *b, const Zip *z, const char *path, int slot, const uint32_t *theme);
void drawing_out_xlsx(ZipOut *z, const Tab *t);
void chart_out_xlsx(const Book *b, ZipOut *z, const Chart *c);
int chart_in_ods(Book *b, const Zip *z, const char *dir, int slot, Chart *c);
void chart_out_ods(const Book *b, ZipOut *z, const Chart *c, const char *ns);
void chart_ranges_ods(const Book *b, ZipOut *z, const Chart *c);
int charts_in(const Tab *t);                              /* (how many of what's over its cells are charts) */

/* pictures, in either (picfile.c) */
Pic *pic_new(void *data, size_t n, const char *name);     /* (data: its own from here. name: for its kind, when its bytes don't tell) */
Pic *pic_in(const Book *b, const Zip *z, const char *part);   /* (NULL: it isn't there. One read before is that one again) */
const char *pic_type(const Pic *p);                       /* ("image/png") */
typedef struct { Pic **v; int n; } Pics;
Pics pics_of(const Book *b);                              /* (each of a book's once; v: free it) */
int pic_at(const Pics *l, const Pic *p);
void settle(const Tab *t, Chart *c, double x, double y);  /* (its corner so far from its cell's: in the cell that's really there) */
int aside(const Chart *c);                                /* (turned so far that it's more on its side than up) */

/* conditional formats, in either (condfile.c): gathered as they're met, and put in their sheets when all of a file's been read */
typedef struct { unsigned has; Style s; int in, side, solid, stops; uint32_t sum[3]; } Dxf;   /* (what a look says; the rest: where in it one is; and a fill's that goes from one colour to another, so many of them) */
typedef struct { Cond c; char *says[7]; int nsays, slot, dxf, order, x14, ncolor, nicon, bad; double prio; char id[40]; } CondRaw;   /* (says: its two formulas and its marks', as written) */
typedef struct { CondRaw *v; int n, cap, on, x14, from, saying; char *where; Text t; Cond *look; Dxf dxf; } CondIn;
int color_in(const Book *b, const Xml *x, uint32_t *c);   /* (.xlsx's ways to say one; 0: whatever's usual) */
int line_in(const char *s);                               /* (a border's: L_...) */
void dxf_part(Book *b, const Xml *x, const char *n, Dxf *d);
int cond_part(CondIn *in, Book *b, int slot, const Xml *x, int k);
void cond_finish(CondIn *in, Book *b, const Dxf *dxf, int ndxf, int dialect);
void dxfs_out(const Book *b, ZipOut *z, int old);         /* (old: its file's own are before ours) */
void conds_out_xlsx(const Book *b, ZipOut *z, int slot, int *dxf);
void conds_ext_xlsx(const Book *b, ZipOut *z, int slot);
typedef const Dxf *(*LookOf)(void *arg, const char *name);
int cond_part_ods(CondIn *in, Book *b, const Xml *x, int k, LookOf look, void *arg);
void conds_out_ods(const Book *b, ZipOut *z, int slot, int first);
void cond_looks_ods(const Book *b, ZipOut *z);
int place_ods(Book *b, const char *a, int *slot, Rect *q);   /* ("'A sheet'.A1:.B9") */
void border_ods(ZipOut *z, const Style *s, int i);        /* (its line on a side: B_...) */
void corner_ods(ZipOut *z, const Tab *t, int r, int c);

/* pivot tables (pivotfile.c), kept as an .xlsx has them. Those that can go into a file being saved are made out first */
void pivots_in(Book *b, const Zip *z, char (*sheet)[256]);   /* (sheet: each one's part) */
int pivots_lost(const Book *b, int all);                  /* (all: the file can't have any) */
int pivots_ready(Book *b);                                /* (how many are to be written) */
void pivots_book_rels(const Book *b, ZipOut *z);
void pivots_book(const Book *b, ZipOut *z);
void pivots_rels(const Book *b, const Tab *t, ZipOut *z);
void parts_out(const Book *b, ZipOut *z);                 /* (all that's kept) */
uint64_t pivot_says(const Book *b, int slot, Rect q);     /* (what's in those cells, in one number) */
int pivot_still(const Book *b, int slot, const Pivot *p); /* (1: what it put there is still there; 0: it isn't; -1: there's nothing there any more) */

/* pivot tables worked out again (pivot.c) */
typedef struct { int done, left, asks; Text text; } Refreshed;   /* (how many were, how many couldn't be; asks: nothing's been done, as some would go over cells with something in them. text: which, a line each. Free text.p) */
Refreshed pivots_refresh(Book *b, int slot, int at, int over);   /* (that sheet's at-th and those that share its cache; at -1: all of them. over: over what's in the way too) */
int pivot_at(const Book *b, int slot, int r, int c);      /* (the one that cell's in, or -1) */
int pivots_here(const Book *b);                           /* (it has some) */

/* one of a sheet's rows: is there anything in the 256 it's in */
int rows_used(const Tab *t, int block);
int cols_used(const Tab *t, int block, int *at);          /* (and which columns have it: how many, in at, which has room for all of them) */
#endif
