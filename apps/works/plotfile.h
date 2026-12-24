/* Charts as files keep them (plotfile.c): OOXML's chart parts and OpenDocument's chart documents. */
#ifndef WORKS_PLOTFILE_H
#define WORKS_PLOTFILE_H
#include "../../common/zip.h"
#include "plot.h"

/* the readers: -1 there's none there, 1 one that's shown as another kind */
/* theme: OOXML's twelve colours as they're named: tx1 bg1 tx2 bg2 accent1..6 hlink folHlink; values: those in the file too */
int plot_in_xml(const Zip *z, const char *path, const uint32_t *theme, int values, Plot *p);
int plot_in_odf(const Zip *z, const char *path, int values, Plot *p);
/* the writers: a series' cells where it says which, else its values. book: the relation to the workbook it's edited with (NULL:
 * none), which plot_book makes, in the entry begun in to: 0 ok */
void plot_out_xml(ZipOut *z, const Plot *p, const char *book);
int plot_book(ZipOut *to, const Plot *p);
void plot_out_odf(ZipOut *z, const Plot *p, const char *ns, double w, double h);   /* (inches) */
#endif
