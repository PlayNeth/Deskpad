/* deskpad-notify: what main.c (the balloons, the bus) and battery.c (the battery alarms) share. */
#ifndef DESKPAD_NOTIFY_H
#define DESKPAD_NOTIFY_H

#include "ui.h"

#include <X11/Xlib.h>
#include <stdint.h>

enum { URGENCY_LOW, URGENCY_NORMAL, URGENCY_CRITICAL };

/* a notification of Deskpad's own: shown here, or sent to the notification daemon that has the bus name.
   `tag` replaces the one shown with the same tag (one balloon per device), and notify_withdraw takes it away. */
void notify_send(const char *title, const char *body, const char *icon, int urgency, const char *tag);
void notify_withdraw(const char *tag);
/* the same, with something to be done when the balloon's clicked: open(arg) (not when another daemon shows it) */
void notify_send_open(const char *title, const char *body, const char *icon, int urgency, const char *tag,
                      void (*open)(const char *arg), const char *arg);
/* a picture sent with a notification, no longer on a card: freed unless a balloon still has it */
void notify_picture_unused(const char *name);

/* (a window that's never shown: menus belong to it, and selections) */
UiWindow *notify_owner(void);

/* trayicon.c: an icon in the taskbar's tray. name: its window's (the taskbar puts it in its place by it); draw into 16 x 16;
   tip: the tooltip's text; press: a mouse button on it. The event's function: 1 when it was this icon's */
#define TRAYICON 16
typedef struct {
	const char *name, *title;
	void (*draw)(Surface *s);
	void (*tip)(char *out, size_t n);
	void (*press)(XButtonEvent *b);
	Window win, tip_win;   /* (trayicon.c's, from here on) */
	Surface buf;
} TrayIcon;
void trayicon_show(TrayIcon *t, int on);   /* (there already: drawn again) */
void trayicon_draw(TrayIcon *t);
int trayicon_event(TrayIcon *t, XEvent *e);

/* the battery alarms: UPower's devices (else the kernel's batteries, looked at every minute) */
void battery_start(void);

/* batterytray.c: the battery's tray icon (has: a computer battery at all; the level of them all) and its events
   (1: used) */
void battery_tray_set(int has, int percent, int charging, int full);
int battery_tray_event(XEvent *e);

/* center.c: the Action Center (the notifications kept, and the quick actions). invoke: a balloon's default action,
   if it's still there (0 when it was) */
void center_start(int (*invoke)(uint32_t id));
void center_add(uint32_t id, const char *app, const char *title, const char *body, const char *icon);
void center_gone(uint32_t id);
int center_has_picture(const char *name);   /* (a card has it) */
int center_dnd(void);
int center_event(XEvent *e);
void center_awake_changed(void);   /* (Keep Awake, on or off: its tile) */

/* keepawake.c: the screen kept on and the computer up, till it's turned off or for so many hours (0: no end) */
void keepawake_set(int on, int hours);
int keepawake_on(void);
void keepawake_menu(int x_root, int y_root);   /* (for how long, chosen from a menu there) */
int keepawake_event(XEvent *e);

/* session.c: deskpad-lock when logind says lock, or before sleeping (Display Properties > Screen Saver) */
void session_start(void);

/* devices.c: Device Connect and Device Disconnect, played when a USB device is plugged in or out */
void devices_start(void);

/* lowdisk.c: a disk that's running out of space said so, once. Its events' function never takes one */
void lowdisk_start(void);
void lowdisk_event(const XEvent *e);

#endif
