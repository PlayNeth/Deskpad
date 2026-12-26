/* The files Write opens and saves: .odt, .docx, .rtf and plain text. */
#ifndef WRITE_FILES_H
#define WRITE_FILES_H
#include "../../common/xml.h"
#include "../../common/zip.h"
#include "text.h"

typedef struct { char *p; size_t n, cap; } Buf;
enum { FILE_ODT, FILE_DOCX, FILE_RTF, FILE_TXT, FILE_KINDS };
Doc *file_load(const char *path, int *kind);   /* (NULL: it couldn't be; kind by what's in it) */
int file_save(Doc *d, const char *path, int kind);
unsigned file_loses(const Doc *d, int kind);   /* (LOST_..., and what that kind can't keep: LOST_LOOKS) */

int docx_load(Doc *d, const char *path);
int docx_save(Doc *d, const char *path);
int odt_load(Doc *d, const char *path);
int odt_save(Doc *d, const char *path);
int rtf_load(Doc *d, const char *data, size_t n);
char *rtf_make(Doc *d, int from, int to, size_t *n);   /* (the body's paragraphs so far: the whole of it, or for the clipboard) */
int txt_load(Doc *d, const char *data, size_t n);
void plain_out(const Doc *d, const Text *b, Buf *o);   /* (a text as plain letters) */

/* text gathered from pieces */
void buf_add(Buf *b, const void *s, size_t n);
static inline const char *buf_str(const Buf *b) { return b->p ? b->p : ""; }
const char *xml_local(const char *name);
void text_whole(char *out, size_t room, const char *s, size_t n);   /* (what goes in it, no character cut) */
enum { LINK_MOST = 2100 };                             /* (an address read from a file: as long as Word's go) */
void link_said(const char *field, char *to, size_t n);   /* (where a HYPERLINK field goes: "#..." a place in the document itself, "" nowhere) */
int field_kind(const char *w);                         /* (what a field's instructions ask for: FIELD_..., 0 something else) */
int time_said(const char *s);                          /* ("2026-01-31T12:00:00", and more perhaps) */
const char *xml_at(const Xml *x, const char *local);   /* (an attribute whatever its prefix) */
void *zip_whole(const Zip *z, const char *name, size_t *n);
/* a part of a zipped document, read as XML; shut, it says whether it was all there and sound (last: what xml_next said last) */
typedef struct { ZipIn f; } XmlPart;
int part_open(const Zip *z, const char *name, XmlPart *p, Xml *x);
void part_shut(Doc *d, XmlPart *p, Xml *x, int last);
int used_in(const Doc *d, uint8_t *pic, uint8_t *word);   /* (its pictures and addresses that are in its text: a mark for each. 1: there are shapes too) */
int *notes_used(const Doc *d, int end, int *n);              /* (its footnotes, or its endnotes, whose numbers are in the body: in their order; free's) */
void zip_attr(ZipOut *z, const char *k, const char *v);
int pic_kind(const void *data, size_t n, const char **kind, int *w, int *h);   /* (a picture's kind and size, from its start; 0: not one that can be shown) */
uint8_t *pic_png(Pic *p, size_t *n);
const char *pic_type(const char *kind);   /* (what goes between "image/" and it, as a type) */
#define PIC_TYPES "<Default Extension=\"png\" ContentType=\"image/png\"/><Default Extension=\"jpeg\" ContentType=\"image/jpeg\"/><Default Extension=\"gif\" ContentType=\"image/gif\"/><Default Extension=\"bmp\" ContentType=\"image/bmp\"/>" \
	"<Default Extension=\"emf\" ContentType=\"image/x-emf\"/><Default Extension=\"wmf\" ContentType=\"image/x-wmf\"/><Default Extension=\"emz\" ContentType=\"image/x-emz\"/><Default Extension=\"wmz\" ContentType=\"image/x-wmz\"/>"
void look_font(Look *l, const char *name);
static inline double kept_in(double v, double lo, double hi) { return v > lo ? v < hi ? v : hi : lo; }   /* (within those; no number at all: the least) */

/* a table as it's read: its cells come one by one, and how many there are is known at its end */
typedef struct { CellLook c; int r, col; } CellIn;
typedef struct { CellIn *cell; int ncell, ccell, r, c, rows, cols, from; int32_t width[64], height[2048]; int nwidth, head, line, align, pad; uint32_t color; } TableIn;
TableIn *tablein_new(int from);
void tablein_cell(TableIn *t, CellLook c);
void tablein_end(Doc *d, Text *b, TableIn *t, int room);   /* (its paragraphs from t->from on are its cells'; room: the page's width, twips) */
void body_ends(Doc *d);                                    /* (a paragraph after a last table; every cell with one) */

/* what a style sets, and nothing of what it doesn't: a list of it, so that one made from another is the other's and then its own */
enum { O_FONT, O_SIZE, O_FLAG, O_COLOR, O_BACK, O_VERT, O_HIDE, O_LETTERS,   /* (these are the letters'; what follows, the paragraph's) */
       O_LEFT, O_RIGHT, O_FIRST, O_BEFORE, O_AFTER, O_LINE, O_RULE, O_ALIGN, O_RTL, O_KEEP, O_WHOLE, O_BREAKS, O_TIGHT, O_NUM, O_LEVEL, O_FILL, O_UNDERLINE, O_TAB, O_OUTLINE, O_END };
typedef struct { uint8_t op; int32_t v, w; char s[48]; } Op;
typedef struct { Op *o; int n, cap; } Ops;
void op_add(Ops *l, int op, int32_t v, int32_t w, const char *s);
void ops_on(const Ops *o, Look *l, Set *s, int *hide);   /* (either may be NULL) */
#endif
