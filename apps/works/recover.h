/* What a program was in the middle of when it was cut off (a crash, the power, the session ended): a copy of the unsaved
 * document is kept as it's worked on, and offered the next time. */
#ifndef WORKS_RECOVER_H
#define WORKS_RECOVER_H
#include <stddef.h>

/* the copies go on by themselves from here. save: writes one there, 0 when it did (run apart: it mustn't touch the display);
 * state: 0 nothing's unsaved, else another number whenever something's changed; path: the document's own file ("" none yet);
 * note: a number to have back with it */
void recover_start(const char *prog, const char *ext, int (*save)(const char *to), long (*state)(void), const char *path, const unsigned *note);
void recover_done(void);                /* (saved, or let go of: no copy's wanted) */
/* one left by a program that's gone: 1, with the copy's path and what it's of. No other program's offered it meanwhile;
 * it's this one's to drop, or to open: then recover_opened keeps it till there's a newer copy, or recover_done */
int recover_look(char *copy, size_t n, char *path, size_t m, unsigned *note);
void recover_drop(const char *copy);
void recover_opened(const char *copy);
#endif
