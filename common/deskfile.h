/* A program's or a shortcut's .desktop file, its [Desktop Entry] read a key at a time (common/deskfile.c). */
#ifndef DESKPAD_DESKFILE_H
#define DESKPAD_DESKFILE_H

#include <stdio.h>

typedef struct {
	char *key, *value;     /* (the line come to: good until the next. The value as it's written, its escapes too) */
	char name[512];        /* (its Name, in the menus' language when it has one there: known once it's been read through) */
	FILE *f;
	char *line;
	size_t cap;
	int in, rank;
	char want[2][112];
} DeskFile;

int deskfile_open(DeskFile *d, const char *path);   /* (0: it can't be read) */
int deskfile_next(DeskFile *d);                     /* (0: that was all, and it's closed. The Name lines aren't among them) */
void deskfile_unescape(char *value);                /* (\s \n \t \r and \\ as what they stand for, in place) */
int deskfile_copy(const char *from, const char *to, int trusted);   /* (to: one that isn't there. trusted: marked as
                                                                      one to run, or -1: as it was. 0 when it's made) */

#endif
