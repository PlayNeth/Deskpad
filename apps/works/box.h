/* The small boxes of Deskpad Works' programs: their OK and Cancel, one at a time, and numbers as the country writes them. */
#ifndef WORKS_BOX_H
#define WORKS_BOX_H
#include "ui.h"

double num(const char *t);                       /* (with the country's mark, a comma or a dot) */
void say(char *o, size_t n, double v);           /* ("1,25", "3") */
int widest(const char *const *t, int n);         /* (of those texts, in the windows' letters) */
void shut(Widget *w);                            /* (a button's: closes its window) */
void ok_cancel(UiWindow *u, void (*ok)(Widget *));
void box_shows(Widget *w, const char *t);        /* (a combo box's list at that item; one not in it, put on top) */

extern UiWindow *small;                          /* (the one that's open; NULL) */
void small_gone(UiWindow *u);
int small_open(UiWindow *over, const char *title, int w, int h);   /* (in the place of the one before) */
#endif
