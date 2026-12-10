/* Open With: the program that opens a kind of file, chosen from the ones installed (or a command of one's
 * own: "java -jar"). Explorer opens it for files (Open With > Choose Program..., or a file nothing opens
 * yet); Folder Options' File Types for a type alone. */
#ifndef DESKPAD_OPENWITH_H
#define DESKPAD_OPENWITH_H

#include <stddef.h>

/* type: their MIME type; files (n of them; none: only the type's program is chosen, and saved); done: after
   a choice (NULL: none) */
void openwith_open(const char *type, const char *const *files, int n, void (*done)(void));
void openwith_close(void);

/* starts the type's program with the files; when none is set yet, Open With asks. 0: started or asking;
   -1: the program's command isn't there (err says so) */
int openwith_launch(const char *type, const char *const *files, int n, char *err, size_t en);

#endif
