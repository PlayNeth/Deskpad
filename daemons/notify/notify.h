/* deskpad-notify: what main.c (the balloons, the bus) and battery.c (the battery alarms) share. */
#ifndef DESKPAD_NOTIFY_H
#define DESKPAD_NOTIFY_H

#include <stdint.h>

enum { URGENCY_LOW, URGENCY_NORMAL, URGENCY_CRITICAL };

/* a notification of Deskpad's own: shown here, or sent to the notification daemon that has the bus name.
   `tag` replaces the one shown with the same tag (one balloon per device), and notify_withdraw takes it away. */
void notify_send(const char *title, const char *body, const char *icon, int urgency, const char *tag);
void notify_withdraw(const char *tag);
/* a picture sent with a notification, no longer on a card: freed unless a balloon still has it */
void notify_picture_unused(const char *name);

/* the battery alarms: UPower's devices (else the kernel's batteries, looked at every minute) */
void battery_start(void);

/* batterytray.c: the battery's tray icon (has: a computer battery at all; the level of them all) and its events
   (1: used) */
#include <X11/Xlib.h>
void battery_tray_set(int has, int percent, int charging, int full);
int battery_tray_event(XEvent *e);

/* center.c: the Action Center (the notifications kept, and the quick actions). invoke: a balloon's default action,
   if it's still there (0 when it was) */
#include <stdint.h>
void center_start(int (*invoke)(uint32_t id));
void center_add(uint32_t id, const char *app, const char *title, const char *body, const char *icon);
void center_gone(uint32_t id);
int center_has_picture(const char *name);   /* (a card has it) */
int center_dnd(void);
int center_event(XEvent *e);

/* session.c: deskpad-lock when logind says lock, or before sleeping (Display Properties > Screen Saver) */
void session_start(void);

/* devices.c: Device Connect and Device Disconnect, played when a USB device is plugged in or out */
void devices_start(void);

#endif
