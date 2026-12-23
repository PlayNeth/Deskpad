/* faketime: timedated (org.freedesktop.timedate1) on the private test bus */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <systemd/sd-bus.h>

static char tz[128] = "America/Maceio";
static int ntp = 1, local_rtc = 0, synced = 1;
static long long offset_us;   /* (SetTime: how far the fake clock is from the real one) */

static int g(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *r, void *u, sd_bus_error *e)
{
	if (!strcmp(prop, "Timezone")) return sd_bus_message_append(r, "s", tz);
	if (!strcmp(prop, "NTP")) return sd_bus_message_append(r, "b", ntp);
	if (!strcmp(prop, "CanNTP")) return sd_bus_message_append(r, "b", 1);
	if (!strcmp(prop, "LocalRTC")) return sd_bus_message_append(r, "b", local_rtc);
	if (!strcmp(prop, "NTPSynchronized")) return sd_bus_message_append(r, "b", synced && ntp);
	struct timespec t; clock_gettime(CLOCK_REALTIME, &t);
	return sd_bus_message_append(r, "t", (uint64_t)((long long)t.tv_sec * 1000000 + t.tv_nsec / 1000 + offset_us));
}
static int set_tz(sd_bus_message *m, void *u, sd_bus_error *e)
{
	const char *s; int i; sd_bus_message_read(m, "sb", &s, &i);
	snprintf(tz, sizeof tz, "%s", s); fprintf(stderr, "faketime: timezone %s\n", s);
	sd_bus_emit_properties_changed(sd_bus_message_get_bus(m), "/org/freedesktop/timedate1", "org.freedesktop.timedate1", "Timezone", NULL);
	return sd_bus_reply_method_return(m, "");
}
static int set_ntp(sd_bus_message *m, void *u, sd_bus_error *e)
{
	int v, i; sd_bus_message_read(m, "bb", &v, &i); ntp = v; fprintf(stderr, "faketime: ntp %d\n", v);
	sd_bus_emit_properties_changed(sd_bus_message_get_bus(m), "/org/freedesktop/timedate1", "org.freedesktop.timedate1", "NTP", NULL);
	return sd_bus_reply_method_return(m, "");
}
static int set_rtc(sd_bus_message *m, void *u, sd_bus_error *e)
{
	int v, f, i; sd_bus_message_read(m, "bbb", &v, &f, &i); local_rtc = v; fprintf(stderr, "faketime: localrtc %d\n", v);
	return sd_bus_reply_method_return(m, "");
}
static int set_time(sd_bus_message *m, void *u, sd_bus_error *e)
{
	int64_t us; int rel, i; sd_bus_message_read(m, "xbb", &us, &rel, &i);
	if (ntp) return sd_bus_error_set(e, "org.freedesktop.timedate1.AutomaticTimeSyncEnabled", "Automatic time synchronization is enabled");
	struct timespec t; clock_gettime(CLOCK_REALTIME, &t);
	offset_us = us - ((long long)t.tv_sec * 1000000 + t.tv_nsec / 1000);
	fprintf(stderr, "faketime: time set to %lld (offset %lld s)\n", (long long)us, offset_us / 1000000);
	return sd_bus_reply_method_return(m, "");
}
static int list(sd_bus_message *m, void *u, sd_bus_error *e)
{
	sd_bus_message *r; sd_bus_message_new_method_return(m, &r);
	sd_bus_message_open_container(r, 'a', "s");
	FILE *f = fopen("/usr/share/zoneinfo/tzdata.zi", "r"); char line[512], name[256];
	while (f && fgets(line, sizeof line, f)) {
		if (line[0] == 'Z' && sscanf(line, "Z %255s", name) == 1) sd_bus_message_append(r, "s", name);
		else if (line[0] == 'L' && sscanf(line, "L %*s %255s", name) == 1) sd_bus_message_append(r, "s", name);
	}
	if (f) fclose(f);
	sd_bus_message_close_container(r);
	int k = sd_bus_send(NULL, r, NULL); sd_bus_message_unref(r); return k;
}
static const sd_bus_vtable vt[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_PROPERTY("Timezone", "s", g, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
	SD_BUS_PROPERTY("NTP", "b", g, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
	SD_BUS_PROPERTY("CanNTP", "b", g, 0, 0),
	SD_BUS_PROPERTY("LocalRTC", "b", g, 0, 0),
	SD_BUS_PROPERTY("NTPSynchronized", "b", g, 0, 0),
	SD_BUS_PROPERTY("TimeUSec", "t", g, 0, 0),
	SD_BUS_METHOD("SetTimezone", "sb", "", set_tz, 0),
	SD_BUS_METHOD("SetNTP", "bb", "", set_ntp, 0),
	SD_BUS_METHOD("SetLocalRTC", "bbb", "", set_rtc, 0),
	SD_BUS_METHOD("SetTime", "xbb", "", set_time, 0),
	SD_BUS_METHOD("ListTimezones", "", "as", list, 0),
	SD_BUS_VTABLE_END};
static char *loc[8] = {"LANG=en_US.UTF-8"};
static int lprop(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *r, void *u, sd_bus_error *e)
{ return sd_bus_message_append_strv(r, loc); }
static int set_locale(sd_bus_message *m, void *u, sd_bus_error *e)
{
	char **v = NULL; int i; sd_bus_message_read_strv(m, &v); sd_bus_message_read(m, "b", &i);
	int end = 0; for (int k = 0; k < 7; k++) { if (!v || !v[k]) end = 1; loc[k] = end ? NULL : strdup(v[k]); }
	for (int k = 0; v && v[k]; k++) fprintf(stderr, "fakelocale: %s\n", v[k]);
	return sd_bus_reply_method_return(m, "");
}
static const sd_bus_vtable lvt[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_PROPERTY("Locale", "as", lprop, 0, 0),
	SD_BUS_METHOD("SetLocale", "asb", "", set_locale, 0),
	SD_BUS_VTABLE_END};
int main(void)
{
	sd_bus *b; if (sd_bus_open_system(&b) < 0) return 1;
	sd_bus_add_object_vtable(b, NULL, "/org/freedesktop/timedate1", "org.freedesktop.timedate1", vt, NULL);
	sd_bus_request_name(b, "org.freedesktop.timedate1", 0);
	sd_bus_add_object_vtable(b, NULL, "/org/freedesktop/locale1", "org.freedesktop.locale1", lvt, NULL);
	sd_bus_request_name(b, "org.freedesktop.locale1", 0);
	for (;;) { int r = sd_bus_process(b, NULL); if (r < 0) return 1; if (!r) sd_bus_wait(b, (uint64_t)-1); }
}
