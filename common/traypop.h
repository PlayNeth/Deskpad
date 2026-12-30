/* What a click on an icon by the clock shows: a small window with no title bar that comes from the icon (or, without one, by
 * the pointer), and has the pointer and the keys while it's there. Escape, a click anywhere else, or another window of the
 * program's closes it. One at a time: the volume's, the network's, Bluetooth's. */
#ifndef DESKPAD_TRAYPOP_H
#define DESKPAD_TRAYPOP_H

#include "trayicon.h"

/* made, its edge in it already: the caller adds what's in it, says how big it is and shows it. gone: it's closed (NULL when it
   couldn't be made) */
UiWindow *traypop_open(const char *title, const char *icon, const TrayIcon *from, void (*gone)(void));
void traypop_fit(int w, int h);   /* its size, and so its place: over the icon, whole on its monitor */
void traypop_show(void);
void traypop_close(void);
Widget *traypop_custom(void (*draw)(Widget *, Surface *));   /* (something in it with a drawing of its own, not placed yet) */
UiWindow *traypop(void);          /* (NULL: there's none) */
int traypop_wanted(Time press);   /* the icon's clicked: 1, open it; there already, it's closed (but by a double-click, which
                                     leaves it there) */
int traypop_event(XEvent *e, Window icon);   /* every X event, from the program's hook: 1 when it closed it (a click on the icon
                                                is the icon's to answer) */

#endif
