/* OpenRaster (.ora): a layered picture as GIMP, Krita and MyPaint exchange them, read and written for comp.h's
 * layers. See ora.c for what goes where in the file. */
#ifndef DESKPAD_ORA_H
#define DESKPAD_ORA_H
#include "comp.h"
#include <stddef.h>

/* 0 on success; otherwise -1 and err says why (translated). Written beside the file, then renamed over it */
int ora_save(const char *path, CompImage *ci, char *err, size_t errn);
/* the picture, or NULL and err says why (translated) */
CompImage *ora_load(const char *path, char *err, size_t errn);

#endif
