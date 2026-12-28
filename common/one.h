/* One of a program at a time: started again, it hands what it was asked to do (files to open, a command) to the one that's
 * running, and is done. */
#ifndef DESKPAD_ONE_H
#define DESKPAD_ONE_H

#include <X11/Xlib.h>
#include <stddef.h>

/* data to the one running, which has it by its got (1: this one's done); with none running this becomes the one others send
   to, or with no got only looks (0). name and prop are what they find each other by: "_DESKPAD_MEDIA", "_DESKPAD_MEDIA_ADD".
   What several sent can come at once, one after the other: each ends as its reader can tell */
int one_send(const char *name, const char *prop, const char *data, size_t n, void (*got)(const char *data, size_t n));
int one_event(XEvent *e);   /* (from the event hook: 1 when it was something sent here) */

/* this one in the place of the one there is by that name, which has its `gone` called, as this one's will be when the next
   comes: for what's asked for anew rather than added to */
void one_instead(const char *name, void (*gone)(void));

/* the files of a command line, whole paths ("--" left out, addresses as they are), each ending in a NUL: malloc'd, n bytes
   (NULL: no memory for them) */
char *one_paths(int argc, char **argv, size_t *n);

#endif
