/* Screenshot: the screen taken, then a part of it chosen and drawn on (editor.c), over the whole screen as
 * Flameshot does; then copied, saved, or opened in Paint (main.c). Or the text there is in it copied (text.c). */
#ifndef DESKPAD_SHOT_H
#define DESKPAD_SHOT_H
#include "raster.h"
#include <stddef.h>

/* (SHOT_EDIT: a picture taken before, put on the screen's at that place; SHOT_TEXT: a part of it for its text, done as soon as
   it's chosen) */
enum { SHOT_REGION, SHOT_WINDOW, SHOT_FULL, SHOT_EDIT, SHOT_TEXT };
enum { DONE_CANCEL, DONE_COPY, DONE_SAVE, DONE_SAVE_AS, DONE_PAINT, DONE_TEXT, DONE_GRAB_FAILED };

/* the screen's picture edited, from a first choice (none: w 0) or a mode; what was asked for, and the part chosen
   in *out (drawn on) */
int editor_run(Image *screen, int mode, int sx, int sy, int sw, int sh, Image *out);

/* whether there's a tesseract, and what it can read: 0, or why text can't be read (needs no display, only i18n_init) */
int text_ready(char *why, size_t n);
/* the picture's text put on the clipboard once it's read, and said so: in the toolkit's loop, which goes on until then. In the
   place of what's being read, by this program or another of it */
void text_read(const Image *im);
void text_stop(void);
#endif
