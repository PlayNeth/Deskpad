/* What the Preview Pane shows of a file (preview.c), read on a thread of its own. */
#ifndef DESKPAD_EXPLORER_PEEK_H
#define DESKPAD_EXPLORER_PEEK_H

#include "explorer.h"

enum { PEEK_NOTHING, PEEK_PICTURE, PEEK_TEXT, PEEK_SOUND };

typedef struct {
	int what;
	Thumb pic;                        /* a picture, a film's frame, a document's page, a sound's cover (premultiplied) */
	char *text;                       /* UTF-8, its tabs made spaces */
	int len, cut;                     /* (cut: there's more of it in the file) */
	double seconds;                   /* a sound's or a film's length; 0: not known */
	char title[256], artist[256];
} Peek;

/* got: on the toolkit's loop, with what the last file asked about has to show (its to keep: peek_free) */
void peek_init(void (*got)(Peek *p));
/* a file to be read (w x h: the room for a picture, in the screen's pixels); whichever was asked about before isn't wanted */
void peek_ask(const char *path, const char *type, int kind, int w, int h);
void peek_drop(void);                 /* (none is) */
void peek_free(Peek *p);              /* (what's in it) */

#endif
