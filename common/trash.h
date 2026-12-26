/* What's deleted, put in the Recycle Bin (common/trash.c). */
#ifndef DESKPAD_TRASH_H
#define DESKPAD_TRASH_H

#include <stddef.h>

/* 0 when it's there, its path in it in where (unless that's NULL), else errno says why: EXDEV: there's none for the
   disk it's on (the caller can offer to delete it for good) */
int file_trash(const char *path, char *where, size_t n);

/* a disk's Trash whose files or info folder is something else, a link say: not to be trusted */
int trash_linked(const char *trash);

#endif
