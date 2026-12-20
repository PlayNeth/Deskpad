/* Photoshop's .psd files, read into layers (comp.h) and written from them: Paint's advanced mode opens and saves
 * them with their layers, blend modes, opacity, fill, masks and clipping kept. Links with zlib (-lz) for the
 * layers some files keep ZIP-compressed. */
#ifndef DESKPAD_PSD_H
#define DESKPAD_PSD_H
#include "comp.h"
#include <stddef.h>

/* the file's layers (or, when it has none, its picture as one layer); NULL with err saying why (translated) */
CompImage *psd_load(const char *path, char *err, size_t errn);
/* 8-bit RGB, each pixel layer as one of Photoshop's, and the picture composited for viewers that don't read
   layers; 0 on success, otherwise err says why (translated) */
int psd_save(const char *path, CompImage *ci, char *err, size_t errn);

#endif
