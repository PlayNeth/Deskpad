/* The toolbar band Explorer and the file dialogs share: Windows 2000's grey, lit from above as later Windows'
 * bars were, its buttons flat until the pointer's over them (a soft blue face then), and their pictures. */
#ifndef DESKPAD_TOOLBAND_H
#define DESKPAD_TOOLBAND_H

#include "draw.h"

#define BAND_H 34       /* (the band; its buttons are 28 high) */
#define BAND_BTN_H 28

enum { BAND_BACK, BAND_FWD, BAND_UP, BAND_CUT, BAND_COPY, BAND_PASTE, BAND_DELETE, BAND_VIEWS, BAND_NEWFOLDER };

void band_draw(Surface *s, int x, int y, int w, int h);           /* the band itself, its line under it */
void band_button(Surface *s, int x, int y, int w, int h, int down);   /* a button lit (or pressed) */
void band_sep(Drawable d, int x, int y, int h);                   /* (a groove between groups: 2 pixels) */
void band_glyph(int which, Drawable d, int x, int y, int on);     /* 20 pixels square (Views: 31 wide, its arrow) */
RGB band_text_off(void);                                          /* (a button's label, greyed) */

/* the folder trees' (Explorer's Folders bar, the dialogs'): an arrow, right or down (9 wide, centred on cy), a pin
   (8 x 12; faint unless lit), a disk's bar of how full it is (5 high), a row's outline under the pointer, and the
   Folders | History tabs (their strip TREE_TAB_H high; tab_at: which one x is on, -1 none) */
#define TREE_TAB_H 24
void nav_arrow(Drawable d, int x, int cy, int open, RGB c);
void nav_pin(Drawable d, int x, int y, int lit, RGB c);
void nav_usage(Drawable d, int x, int y, int w, double used, int sel);
void nav_hover(Drawable d, int x, int y, int w, int h);
void nav_tabs(Surface *s, int x, int y, int w, int which);
int nav_tab_at(int x0, int x, int which);

#endif
