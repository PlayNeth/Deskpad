/* A balloon by the clock (org.freedesktop.Notifications): the session bus opened for it and closed again. */
#include "notice.h"
#include "sdbus.h"

#include <stdint.h>

void notice(const char *app, const char *icon, const char *title, const char *body, int ms)
{
	sd_bus *bus = NULL;
	if (sd_bus_open_user(&bus) < 0)
		return;
	sd_bus_set_method_call_timeout(bus, 2000000);   /* (two seconds: a notifier that doesn't answer isn't waited on) */
	sd_bus_call_method(bus, "org.freedesktop.Notifications", "/org/freedesktop/Notifications",
	                   "org.freedesktop.Notifications", "Notify", NULL, NULL, "susssasa{sv}i", app, (uint32_t)0, icon,
	                   title, body, 0, 0, ms);
	sd_bus_flush_close_unref(bus);
}
