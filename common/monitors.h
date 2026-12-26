/* The monitors, in the screen's pixels, and only what's on the screen of them: a server can say a monitor is larger
   than its screen, as XLibre's Xvfb does, and what's put in its middle, or made as large, would be partly off it. */
#ifndef DESKPAD_MONITORS_H
#define DESKPAD_MONITORS_H

#include <X11/Xlib.h>

typedef struct { int x, y, w, h, primary; } MonRect;

/* how many there are (up to max), at least one: with nothing said of them, the whole screen. sw, sh: its size, or 0, 0 to ask */
int mon_read(Display *dpy, int sw, int sh, MonRect *m, int max);
MonRect mon_main(Display *dpy, int sw, int sh);      /* the main one */
MonRect mon_at(Display *dpy, int x, int y);          /* the one x, y is on (off them all: the nearest) */
MonRect mon_pointer(Display *dpy);                   /* the one the pointer's on */
MonRect mon_free(Display *dpy, int x, int y);        /* the one x, y is on, less the taskbar on it (as Deskpad says) */

#endif
