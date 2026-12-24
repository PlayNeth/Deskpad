/* Screenshot: the screen taken, then a part of it chosen and drawn on (editor.c), over the whole screen as
 * Flameshot does; then copied, saved, or opened in Paint (main.c). */
#ifndef DESKPAD_SHOT_H
#define DESKPAD_SHOT_H
#include "raster.h"

enum { SHOT_REGION, SHOT_WINDOW, SHOT_FULL, SHOT_EDIT };   /* (SHOT_EDIT: a picture taken before, put on the screen's at that place) */
enum { DONE_CANCEL, DONE_COPY, DONE_SAVE, DONE_SAVE_AS, DONE_PAINT, DONE_GRAB_FAILED };

/* the screen's picture edited, from a first choice (none: w 0) or a mode; what was asked for, and the part chosen
   in *out (drawn on) */
int editor_run(Image *screen, int mode, int sx, int sy, int sw, int sh, Image *out);
#endif
