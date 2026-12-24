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
void text_add(Text *t, const char *s, size_t n);
void text_printf(Text *t, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
Text part_whole(const Zip *z, const char *name);          /* (one of a file's parts; p NULL: it isn't there, or it's empty) */
const char *text_of(const Text *t);                       /* ("" when there's none yet) */
const char *xml_local(const char *name);                  /* (a tag's name without its prefix) */
char *num_text(double d, char *out, size_t n);            /* (as short as says it exactly) */
double attr_num(const Xml *x, const char *k, double none);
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

/* one of a sheet's rows: is there anything in the 256 it's in */
int rows_used(const Tab *t, int block);
#endif
