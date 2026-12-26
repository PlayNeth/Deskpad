/* How long the computer's been left alone, as the X server counts it (its IDLETIME: the last key or move of the pointer,
 * anywhere), and ending that for what X doesn't hear of: a game controller, or a program that says someone's there. */
#ifndef DESKPAD_IDLE_H
#define DESKPAD_IDLE_H

#include <X11/Xlib.h>

long idle_ms(Display *d);      /* (0 when the server doesn't say) */
void idle_reset(Display *d);   /* counted from now again, and the monitor on if it had been turned off */
/* the same, and the screen saver goes as a key makes it go: the password asked for when it's to be */
void idle_wake(Display *d);

#endif
