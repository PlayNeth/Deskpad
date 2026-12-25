/* The desktop's slide show: which pictures are in it, how long each stays, and which comes next. Display Properties
 * chooses them, Deskpad shows them, and the locked screen has the one that's there.
 *   deskpad.conf [slideshow]: on, every (seconds), shuffle
 *   ~/.config/deskpad/slideshow.list: a picture a line, in order; one with a # before it is listed, not shown */
#ifndef DESKPAD_SLIDES_H
#define DESKPAD_SLIDES_H

#include "config.h"

#include <X11/Xlib.h>

#define SLIDES_MAX 2000
#define SLIDES_EVERY 1800     /* (half an hour, till another's chosen) */
#define SLIDES_LEAST 10       /* (however little the file says) */

typedef struct {
	char **path;
	char *in;                 /* (which are shown: ticked) */
	int n, cap;
	int on, every, shuffle;
	int listed;               /* (the list was there: one's been chosen before) */
} Slides;

void slides_load(Slides *s, const Config *c);     /* (c: deskpad.conf) */
void slides_free(Slides *s);
int slides_add(Slides *s, const char *path, int in);   /* where it is in it (there already: as it was); -1 when it can't be */
void slides_remove(Slides *s, int i);
int slides_shown(const Slides *s);                /* how many are ticked */
void slides_set(const Slides *s, Config *c);      /* on, every and shuffle, into c */
int slides_save_list(const Slides *s);            /* 0 on success */

/* the one after `now` that's shown and can be read, in order, or by the seed's shuffling (another seed once all have been:
   none comes again before that, nor twice running); NULL when there's no other */
const char *slides_next(const Slides *s, const char *now, unsigned *seed);

/* what other programs do to the desktop's picture (deskpad.conf, and the list): -1 when it couldn't be kept. "reload" is then to
   be told to Deskpad (ui_deskpad_command) */
int wallpaper_set(const char *path, const char *fit);   /* this one, and no slide show (fit NULL: laid out as the last was, but not tiled) */
int slides_put(char *const *paths, int n, int *on);     /* these in the show too, which begins once there are two to show (*on: it's on) */

/* the picture that's on the desktop, as Deskpad says on the root window ("": none): 0 when it hasn't said */
int slides_current(Display *d, char *out, size_t n);
void slides_say(Display *d, const char *path);

#endif
