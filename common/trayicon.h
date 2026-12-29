/* An icon in the taskbar's tray (the freedesktop System Tray protocol, over XEmbed): its window, put in the tray there is
 * and in any that comes along later, its tooltip, whole on the monitor the icon's on, and its events. What's drawn, said and
 * done is the program's whose it is: the volume, the network and Bluetooth, the battery, Keep Awake, the Action Center,
 * updates, a recording going on. */
#ifndef DESKPAD_TRAYICON_H
#define DESKPAD_TRAYICON_H

#include "ui.h"

#define TRAYICON 16

typedef struct TrayIcon {
	const char *name, *title;          /* its window's: the taskbar puts it in its place by the name (src/tray.c) */
	void (*draw)(Surface *s);          /* into 16 x 16 */
	void (*tip)(char *out, size_t n);  /* the tooltip's text, a line or more ("": nothing now). NULL: it has none */
	void (*press)(XButtonEvent *b);    /* a mouse button on it (its tooltip's gone) */
	void (*tip_over)(void);            /* the tooltip's time is up, or the pointer's gone from the icon. May be NULL */
	int keep_tip;                      /* what the tooltip says is news: the pointer going doesn't take it away */
	Window win, tip_win;               /* (trayicon.c's, from here on) */
	Surface buf;
	int on;
} TrayIcon;

void trayicon_show(TrayIcon *t, int on);   /* put there, or taken away (there already: drawn again) */
int trayicon_event(TrayIcon *t, XEvent *e);   /* every X event, from the program's hook: 1 when it was this icon's */
void trayicon_say(TrayIcon *t, const char *text, int ms);   /* the tooltip now, for so long (text NULL: its own) */
Window trayicon_tip_at(const char *text, int x, int y);   /* a tooltip like theirs somewhere else on the screen (None: no text);
                                                              the caller takes it away */
void trayicon_hush(TrayIcon *t);   /* no tooltip, nor one about to come */
/* where something w x h that comes from the icon goes (its slider), gap away from it: over it, or under it where there's no
   room, centred, and whole on the icon's monitor */
void trayicon_place(const TrayIcon *t, int w, int h, int gap, int *x, int *y);

#endif
