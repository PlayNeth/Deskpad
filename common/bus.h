/* D-Bus, through sd-bus (libsystemd; elogind and basu give the same API without systemd): the system bus and
 * the session bus, each connected once and heard in the toolkit's loop, so signals and replies arrive while the
 * windows run. Programs that link this: the Control Panel, Explorer, deskpad-notify and deskpad-polkit (Deskpad
 * itself doesn't need it). */
#ifndef DESKPAD_BUS_H
#define DESKPAD_BUS_H

#include <stddef.h>
#include "sdbus.h"

/* the system bus (NULL: none, and it isn't tried again); its messages are handled from ui_run() */
sd_bus *bus_system(void);
/* the session bus, the same way (the helpers below are the system bus's) */
sd_bus *bus_session(void);
/* after something was sent or a call was answered: what's queued gets handled, and the next timeout is
   waited for (the helpers below do it themselves) */
void bus_kick(void);

/* a string property, or a method that answers one string; 0 when it worked */
int bus_get_string(const char *dest, const char *path, const char *iface, const char *prop, char *out, size_t n);
int bus_call_string(const char *dest, const char *path, const char *iface, const char *method, char *out, size_t n);

int bus_get_bool(const char *dest, const char *path, const char *iface, const char *prop, int *out);
/* a method called without waiting (polkit may ask for a password: up to two minutes): done(NULL, arg) when it
   worked, done(the error's message, arg) when not; -1 when it couldn't be sent (done isn't called then) */
int bus_call_async(const char *dest, const char *path, const char *iface, const char *method,
                   void (*done)(const char *error, void *arg), void *arg, const char *types, ...);

/* the same in two steps, for arguments varargs can't give (a string array): the call, to append to (NULL: no
   bus), then sent (it's unreferenced: sent or not) */
sd_bus_message *bus_new_call(const char *dest, const char *path, const char *iface, const char *method);
int bus_send_async(sd_bus_message *m, void (*done)(const char *error, void *arg), void *arg);
/* ...waiting that long for the answer (formatting a disk takes its time) */
int bus_send_async_for(sd_bus_message *m, int seconds, void (*done)(const char *error, void *arg), void *arg);
/* a string array property (the caller frees it: each string, then the array); 0 when it worked */
int bus_get_strv(const char *dest, const char *path, const char *iface, const char *prop, char ***out);

/* PropertiesChanged of `iface` on `path` (any path: NULL): cb(userdata) once the signal comes. The slot is the
   caller's, to sd_bus_slot_unref() when it's no longer wanted. */
sd_bus_slot *bus_on_changed(const char *dest, const char *path, const char *iface, void (*cb)(void *), void *userdata);

/* a service's name on the system bus: cb(1, userdata) when it comes or another takes its place, cb(0, userdata) when
   it goes. The slot as above. */
sd_bus_slot *bus_on_owner(const char *name, void (*cb)(int here, void *userdata), void *userdata);
/* the same on either bus: a program's own name there too (":1.42"), for when it leaves */
sd_bus_slot *bus_on_owner_of(sd_bus *b, const char *name, void (*cb)(int here, void *userdata), void *userdata);

#endif
