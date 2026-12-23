/* A PDF's insides: its objects read as they're asked for, changed, and written back after what was there already, as the format
 * has it for changes. So a change undone is only the file ending where it did before. No window here, and no drawing. */
#ifndef FOLIO_PDF_H
#define FOLIO_PDF_H
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

static inline void *grown(void *p, size_t n)
{
	if (!(p = realloc(p, n ? n : 1)))
		abort();
	return p;
}

enum { P_NULL, P_BOOL, P_INT, P_REAL, P_STR, P_NAME, P_ARR, P_DICT, P_STREAM, P_REF };
typedef struct Obj Obj;
struct Obj {
	uint8_t t, own;                  /* (own: a stream's bytes are ours, made here: not packed, not encrypted yet) */
	int n, cap;                      /* (how many things or pairs; a string's or name's length) */
	union {
		long long i;
		double r;
		char *s;
		Obj *v;                      /* (an array's; a dictionary's: each key, a name, and then its value) */
		struct { int num, gen; } ref;
	};
	const uint8_t *data; size_t len; /* (a stream's, as the file has them) */
	int num, gen;                    /* (a stream's own number: what it's encrypted with) */
};

typedef struct Pdf Pdf;
enum { PDF_OK, PDF_BAD, PDF_PASSWORD, PDF_LOCKED };   /* (LOCKED: encrypted in a way that isn't known here) */
Pdf *pdf_open(const uint8_t *data, size_t n, const char *password, int *why);   /* (the bytes are copied) */
Pdf *pdf_blank(void);
void pdf_free(Pdf *p);
const uint8_t *pdf_bytes(const Pdf *p, size_t *n);
int pdf_may_change(const Pdf *p);        /* (0: its owner forbade it) */
int pdf_signed(Pdf *p);                  /* (somebody signed it: what's before a change mustn't move) */
int pdf_encrypted(const Pdf *p);

/* ---- looked at ---- */
Obj *pdf_obj(Pdf *p, int num);           /* (never NULL: P_NULL for what isn't there) */
Obj *pdf_is(Pdf *p, Obj *o);             /* (what a reference is of) */
Obj *pdf_at(Pdf *p, Obj *dict, const char *key);        /* (likewise; dict may be a reference or a stream) */
Obj *pdf_raw(Pdf *p, Obj *dict, const char *key);       /* (the reference itself; NULL: not there) */
Obj *pdf_nth(Pdf *p, Obj *arr, int i);
double pdf_num(const Obj *o, double other);
int pdf_int(const Obj *o, int other);
int pdf_name_is(const Obj *o, const char *name);
int pdf_rect(Pdf *p, Obj *arr, double r[4]);            /* (left, bottom, right, top; 0: it isn't one) */
char *pdf_text(const Obj *str);          /* (UTF-8, to be freed) */
uint8_t *pdf_unpacked(Pdf *p, Obj *stream, size_t *n);  /* (to be freed; NULL: packed some way that isn't known, or broken) */
Obj *pdf_trailer(Pdf *p);
Obj *pdf_root(Pdf *p);

typedef struct { int num; double box[4]; int turn; } PdfPage;   /* (box: what's shown of it, in its own points; turn: 0, 90, 180, 270) */
int pdf_pages(Pdf *p);
const PdfPage *pdf_page(Pdf *p, int i);
void pdf_page_size(const PdfPage *g, double *w, double *h);     /* (as it's seen) */
void pdf_to_page(const PdfPage *g, double x, double y, double *px, double *py);     /* (from the top left, as it's seen, to its own points) */
void pdf_from_page(const PdfPage *g, double px, double py, double *x, double *y);
int pdf_page_of(Pdf *p, int num);        /* (-1) */

/* ---- made ---- */
Obj pdf_mint(long long i);
Obj pdf_mreal(double r);
Obj pdf_mname(Pdf *p, const char *s);
Obj pdf_mstr(Pdf *p, const void *s, size_t n);
Obj pdf_mtext(Pdf *p, const char *utf8);
Obj pdf_mref(int num);
Obj pdf_marr(void);
Obj pdf_mdict(void);
Obj pdf_mstream(Pdf *p, const void *data, size_t n);    /* (its dictionary empty) */
void pdf_push(Pdf *p, Obj *arr, Obj v);
void pdf_set(Pdf *p, Obj *dict, const char *key, Obj v);
void pdf_unset(Obj *dict, const char *key);
Obj pdf_copy(Pdf *p, const Obj *o);      /* (all of it, not what it refers to) */

/* ---- changed: any number of these, and pdf_commit writes them ---- */
int pdf_new(Pdf *p, Obj o);              /* (its number) */
Obj *pdf_touch(Pdf *p, int num);         /* (to be changed) */
int pdf_commit(Pdf *p, const char *what);
unsigned pdf_state(const Pdf *p);        /* (a number for what it is now: the same after an undo that goes back to it) */
int pdf_undo(Pdf *p, int redo);          /* (1: it was) */
const char *pdf_undo_name(const Pdf *p, int redo);      /* (NULL: nothing to) */
void pdf_pages_changed(Pdf *p);
int pdf_import(Pdf *to, Pdf *from, int num);            /* (an object and all it refers to, but pages: its number there; once each) */
Obj pdf_bring(Pdf *to, Pdf *from, const Obj *o);         /* (likewise, one that has no number) */
void pdf_import_done(Pdf *to);
void pdf_import_as(Pdf *to, int num, int is);           /* (what from's num is there already; after a pdf_import of 0, which says from where) */

/* written anew, without what nothing refers to any more: to be freed */
uint8_t *pdf_whole(Pdf *p, size_t *n);
#endif
