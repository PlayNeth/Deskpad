/* Zip files, as documents are kept in (.ods, .xlsx...): read an entry at a time, unpacked as it's asked for and never
 * the whole of it in memory; and written the same way. */
#ifndef DESKPAD_ZIP_H
#define DESKPAD_ZIP_H
#include <stddef.h>
#include <stdint.h>
#include <zlib.h>

typedef struct { const uint8_t *map; size_t size; size_t dir; unsigned n; int fd; } Zip;
typedef struct { z_stream z; const uint8_t *in; size_t left; uint64_t out, max; int method, on, done, bad; uint32_t sum, told; } ZipIn;   /* (sum: what's been read so far; told: what the zip says it all comes to) */

int zip_open(Zip *z, const char *path);   /* 0 ok */
void zip_close(Zip *z);
int zip_entry(const Zip *z, const char *name, ZipIn *in);   /* 0 ok: ready to be read */
size_t zip_read(void *in, char *buf, size_t n);             /* (0: its end, or it's broken: in->bad) */
void zip_end(ZipIn *in);

/* one being made: each entry begun, written and ended in turn. What goes wrong is remembered, and zip_make_end says so
   (-1), taking the unfinished file away */
typedef struct ZipOut ZipOut;
ZipOut *zip_make(const char *path);                  /* (NULL: one that goes into another, by zip_make_into) */
void zip_begin(ZipOut *z, const char *name, int packed);
void zip_write(ZipOut *z, const void *data, size_t n);
void zip_put(ZipOut *z, const char *text);
void zip_printf(ZipOut *z, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void zip_text(ZipOut *z, const char *s, size_t n);   /* (as XML has it: & < > and quotes written out) */
const char *zip_letter(char c);                      /* (how it writes that one out; NULL: as it is) */
int zip_make_end(ZipOut *z);
int zip_make_into(ZipOut *z, ZipOut *to);            /* (all of it as what's in to's entry: a workbook in a presentation) */
#endif
