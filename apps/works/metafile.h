/* Windows' own drawings, WMF and EMF (and the same zipped, .wmz and .emz): what documents from Office have for logos,
 * diagrams and older equations. A file is the list of what was drawn, played here on a picture in memory. (EMF+, which
 * some have beside it, isn't read: the plain drawing that comes with it is.) */
#ifndef DESKPAD_METAFILE_H
#define DESKPAD_METAFILE_H
#include "../../common/image.h"

const char *metafile_kind(const void *data, size_t n);         /* ("wmf", "emf", "wmz", "emz"; NULL: something else) */
int metafile_size(const void *data, size_t n, int *w, int *h); /* (as big as it says it is, at 96 dots an inch; 0: it could be read) */
int metafile_read(const void *data, size_t n, Image *img);     /* (drawn at twice that, or a size like it; 0 when there was something in it) */

int symbol_char(int c, const char *font);   /* (a letter of Symbol's or Wingdings' as what it shows; as it was, not known) */
#endif
