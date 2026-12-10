/* deskpad-lock: the screen savers and the locked screen. */
#ifndef DESKPAD_LOCK_H
#define DESKPAD_LOCK_H

#define _GNU_SOURCE
#include "draw.h"
#include "font.h"

#include <time.h>
#include <unistd.h>

enum { S_BLANK, S_STARFIELD, S_MYSTIFY, S_MARQUEE, S_LOGO, NSAVER_IDS };
extern const char *const saver_ids[];   /* (as deskpad.conf [screensaver] name has them) */

int saver_find(const char *name);   /* -1: not one of them */
void saver_start(Display *dpy, int which, int w, int h);   /* from the start, for that size */
void saver_frame(Surface *s);       /* the next frame, all of it */
void saver_pad(Drawable d, int x, int y, int k);   /* Deskpad's legal pad, k pixels to its 16 */

#endif
