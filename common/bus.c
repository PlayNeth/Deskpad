/* The buses in the toolkit's loop: each one's descriptor is watched, and a timer wakes the loop for the
 * bus's own timeouts (calls that never got an answer). */
#define _GNU_SOURCE
#include "bus.h"
#include "ui.h"

#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* the system bus, and the session bus (the programs that want it: notifications, the polkit agent) */
static struct { sd_bus *b; int tried, fd; } buses[2];

static void process(void *arg);

static void schedule(int i)
{
	uint64_t at = 0;
	ui_timer_cancel(process, &buses[i]);
	if (!buses[i].b || sd_bus_get_timeout(buses[i].b, &at) < 0 || at == UINT64_MAX)
		return;
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	uint64_t now = (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
	ui_timer(at <= now ? 0 : (int)((at - now + 999) / 1000), process, &buses[i]);
}

static void process(void *arg)
{
	int i = arg == &buses[1];
	sd_bus *b = buses[i].b;
	if (!b)
		return;
	int r;
	while ((r = sd_bus_process(b, NULL)) > 0)
		;
	if (r < 0) {   /* (the bus went away: dbus restarted; nothing more comes from it) */
		ui_unwatch(buses[i].fd);   /* (it has closed it already, and wouldn't say which it was) */
		ui_timer_cancel(process, &buses[i]);
		buses[i].b = sd_bus_flush_close_unref(b);
		return;
	}
	schedule(i);
}

void bus_kick(void)
{
	for (int i = 0; i < 2; i++) {
		if (!buses[i].b)
			continue;
		sd_bus_flush(buses[i].b);
		ui_timer_cancel(process, &buses[i]);
		ui_timer(0, process, &buses[i]);   /* (from the loop: never inside the caller's own handler) */
	}
}

static sd_bus *open_bus(int i)
{
	if (buses[i].b || buses[i].tried)
		return buses[i].b;
	buses[i].tried = 1;
	if ((i ? sd_bus_open_user(&buses[i].b) : sd_bus_open_system(&buses[i].b)) < 0) {
		buses[i].b = NULL;
		return NULL;
	}
	/* (polkit may ask for a password: changing the power profile, mounting a disk) */
	sd_bus_set_allow_interactive_authorization(buses[i].b, 1);
	ui_watch(buses[i].fd = sd_bus_get_fd(buses[i].b), process, &buses[i]);
	bus_kick();
	return buses[i].b;
}

sd_bus *bus_system(void)
{
	return open_bus(0);
}

sd_bus *bus_session(void)
{
	return open_bus(1);
}

int bus_get_string(const char *dest, const char *path, const char *iface, const char *prop, char *out, size_t n)
{
	sd_bus *b = bus_system();
	char *s = NULL;
	int r = b ? sd_bus_get_property_string(b, dest, path, iface, prop, NULL, &s) : -1;
	bus_kick();
	if (r < 0)
		return -1;
	snprintf(out, n, "%s", s);
	free(s);
	return 0;
}

int bus_call_string(const char *dest, const char *path, const char *iface, const char *method, char *out, size_t n)
{
	sd_bus *b = bus_system();
	sd_bus_message *reply = NULL;
	const char *s = NULL;
	int r = b ? sd_bus_call_method(b, dest, path, iface, method, NULL, &reply, "") : -1;
	if (r >= 0)
		r = sd_bus_message_read(reply, "s", &s);
	if (r >= 0)
		snprintf(out, n, "%s", s);
	sd_bus_message_unref(reply);
	bus_kick();
	return r < 0 ? -1 : 0;
}

typedef struct { void (*cb)(void *); void *userdata; char iface[128]; } Changed;

static int changed_signal(sd_bus_message *m, void *userdata, sd_bus_error *err)
{
	(void)err;
	Changed *c = userdata;
	const char *iface = NULL;
	if (sd_bus_message_read(m, "s", &iface) >= 0 && iface && !strcmp(iface, c->iface))
		c->cb(c->userdata);
	return 0;
}

static void free_changed(void *p)
{
	free(p);
}

sd_bus_slot *bus_on_changed(const char *dest, const char *path, const char *iface, void (*cb)(void *), void *userdata)
{
	sd_bus *b = bus_system();
	Changed *c = b ? calloc(1, sizeof *c) : NULL;
	if (!c)
		return NULL;
	c->cb = cb;
	c->userdata = userdata;
	snprintf(c->iface, sizeof c->iface, "%s", iface);
	sd_bus_slot *slot = NULL;
	if (sd_bus_match_signal(b, &slot, dest, path, "org.freedesktop.DBus.Properties", "PropertiesChanged",
	                        changed_signal, c) < 0) {
		free(c);
		return NULL;
	}
	sd_bus_slot_set_destroy_callback(slot, free_changed);
	bus_kick();
	return slot;
}

typedef struct { void (*cb)(int, void *); void *userdata; } Owner;

static int owner_signal(sd_bus_message *m, void *userdata, sd_bus_error *err)
{
	(void)err;
	Owner *o = userdata;
	const char *name, *old, *now;
	if (sd_bus_message_read(m, "sss", &name, &old, &now) > 0)
		o->cb(*now != 0, o->userdata);
	return 0;
}

sd_bus_slot *bus_on_owner(const char *name, void (*cb)(int here, void *userdata), void *userdata)
{
	return bus_on_owner_of(bus_system(), name, cb, userdata);
}

sd_bus_slot *bus_on_owner_of(sd_bus *b, const char *name, void (*cb)(int here, void *userdata), void *userdata)
{
	Owner *o = b ? calloc(1, sizeof *o) : NULL;
	if (!o)
		return NULL;
	o->cb = cb;
	o->userdata = userdata;
	char match[400];   /* (that name only: every program that connects has one, and they come and go all the time) */
	snprintf(match, sizeof match, "type='signal',sender='org.freedesktop.DBus',path='/org/freedesktop/DBus',"
	         "interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='%s'", name);
	sd_bus_slot *slot = NULL;
	if (sd_bus_add_match(b, &slot, match, owner_signal, o) < 0) {
		free(o);
		return NULL;
	}
	sd_bus_slot_set_destroy_callback(slot, free);
	bus_kick();
	return slot;
}

int bus_get_bool(const char *dest, const char *path, const char *iface, const char *prop, int *out)
{
	sd_bus *b = bus_system();
	sd_bus_message *reply = NULL;
	int v = 0, r = b ? sd_bus_get_property(b, dest, path, iface, prop, NULL, &reply, "b") : -1;
	if (r >= 0)
		r = sd_bus_message_read(reply, "b", &v);
	sd_bus_message_unref(reply);
	bus_kick();
	if (r < 0)
		return -1;
	*out = v;
	return 0;
}

typedef struct { void (*done)(const char *error, void *arg); void *arg; } Pending;

static int call_replied(sd_bus_message *m, void *userdata, sd_bus_error *err)
{
	(void)err;
	Pending *p = userdata;
	const sd_bus_error *e = sd_bus_message_get_error(m);
	if (p->done)
		p->done(e ? (e->message ? e->message : e->name) : NULL, p->arg);
	free(p);
	return 1;
}

sd_bus_message *bus_new_call(const char *dest, const char *path, const char *iface, const char *method)
{
	sd_bus *b = bus_system();
	sd_bus_message *m = NULL;
	if (!b || sd_bus_message_new_method_call(b, &m, dest, path, iface, method) < 0)
		return NULL;
	sd_bus_message_set_allow_interactive_authorization(m, 1);
	return m;
}

int bus_send_async(sd_bus_message *m, void (*done)(const char *error, void *arg), void *arg)
{
	return bus_send_async_for(m, 120, done, arg);   /* (a password may be asked) */
}

int bus_send_async_for(sd_bus_message *m, int seconds, void (*done)(const char *error, void *arg), void *arg)
{
	Pending *p = m ? calloc(1, sizeof *p) : NULL;
	int r = p ? 0 : -1;
	if (p) {
		p->done = done;
		p->arg = arg;
		r = sd_bus_call_async(sd_bus_message_get_bus(m), NULL, m, call_replied, p, (uint64_t)seconds * 1000000ull);
		if (r < 0)
			free(p);
	}
	sd_bus_message_unref(m);
	bus_kick();
	return r < 0 ? -1 : 0;
}

int bus_call_async(const char *dest, const char *path, const char *iface, const char *method,
                   void (*done)(const char *error, void *arg), void *arg, const char *types, ...)
{
	sd_bus_message *m = bus_new_call(dest, path, iface, method);
	if (m && types && *types) {
		va_list ap;
		va_start(ap, types);
		int r = sd_bus_message_appendv(m, types, ap);
		va_end(ap);
		if (r < 0)
			m = sd_bus_message_unref(m);
	}
	return bus_send_async(m, done, arg);
}

int bus_get_strv(const char *dest, const char *path, const char *iface, const char *prop, char ***out)
{
	sd_bus *b = bus_system();
	*out = NULL;
	int r = b ? sd_bus_get_property_strv(b, dest, path, iface, prop, NULL, out) : -1;
	bus_kick();
	return r < 0 ? -1 : 0;
}
