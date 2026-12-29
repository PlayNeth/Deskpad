/* A list whose rows its owner draws, each as tall as it says: Add/Remove Programs' (the chosen one taller, with its details and
 * its button), the pop-ups' by the clock, the Fonts folder's. This scrolls, chooses and passes clicks on. */
#ifndef DESKPAD_ROWS_H
#define DESKPAD_ROWS_H

#include "ui.h"

typedef struct Rows Rows;
typedef struct {
	int (*count)(void);
	int (*height)(int i, int selected);
	int (*selectable)(int i);                     /* (NULL: all are; a heading isn't) */
	void (*draw)(Surface *s, int i, int selected, int x, int y, int w, int h);
	/* a click in row i at (x, y) within it; 1 when it was on something there (a button, a link) */
	int (*click)(int i, int x, int y, int w, int h);
	void (*changed)(int i);                       /* the selection moved */
	void (*activate)(int i);                      /* Enter, a double-click */
	void (*context)(int i, int x_root, int y_root);   /* a right-click (which chooses the row; -1: none under it) */
	const char *(*name)(int i);                   /* what typing its first letters finds (NULL: nothing does) */
	const char *empty;                            /* (said when there's nothing) */
	int (*width)(int i);                          /* (how wide row i's content is: wider than the list, it scrolls
	                                                 sideways; NULL: it never does) */
} RowsKind;
Rows *rows_add(UiWindow *uw, int x, int y, int w, int h, const RowsKind *k);
Widget *rows_widget(Rows *r);
int rows_selected(Rows *r);
void rows_select(Rows *r, int i);
void rows_mark(Rows *r, int i);                   /* (the same, nobody told) */
void rows_moved(Rows *r, int i);                  /* (the row chosen is i now, others having come or gone: it stays scrolled as it is) */
void rows_reset(Rows *r);                         /* (new contents: the top, nothing chosen) */
void rows_set_empty(Rows *r, const char *text);
/* drawing a row's parts */
void rows_button(Surface *s, int x, int y, int w, int h, const char *label, int pressed, int disabled);
void rows_icon(Surface *s, const char *name, int x, int y, int size);

#endif
