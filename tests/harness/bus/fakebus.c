/* fakebus: logind and power-profiles-daemon (and later UDisks2) on a private bus, for testing Deskpad.
   fakebus [ppd-name: hadess|upower]   ; "fakebus-ctl" style changes come through properties set on the bus */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <systemd/sd-bus.h>
#include <poll.h>
#include <time.h>
#include <unistd.h>

/* (where its files go: the folder FAKE_RUN names, bus.sh's; /tmp without it) */
static const char *run_dir(void) { const char *d = getenv("FAKE_RUN"); return d && *d ? d : "/tmp"; }
static int held[16], nheld;   /* (delay inhibitors: our ends of their pipes) */
static int inhibit(sd_bus_message *m, void *u, sd_bus_error *e)
{
	int p[2];
	if (pipe(p) != 0) return -1;
	held[nheld++ % 16] = p[0];
	fprintf(stderr, "fakebus: inhibitor taken\n");
	int r = sd_bus_reply_method_return(m, "h", p[1]);
	close(p[1]);
	return r;
}
static long ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000 + t.tv_nsec / 1000000; }
/* Suspend: PrepareForSleep(true), waits for the delay inhibitors (5 s at most), "sleeps" 2 s, PrepareForSleep(false) */
static int suspend(sd_bus_message *m, void *u, sd_bus_error *e)
{
	sd_bus *b = sd_bus_message_get_bus(m);
	sd_bus_reply_method_return(m, "");
	sd_bus_emit_signal(b, "/org/freedesktop/login1", "org.freedesktop.login1.Manager", "PrepareForSleep", "b", 1);
	sd_bus_flush(b);
	long t0 = ms();
	for (int i = 0; i < nheld && i < 16; i++) {
		struct pollfd pf = {held[i], POLLIN, 0};
		long left = 5000 - (ms() - t0);
		if (left > 0 && poll(&pf, 1, (int)left) > 0) { close(held[i]); held[i] = -1; }
	}
	int stuck = 0; for (int i = 0; i < nheld && i < 16; i++) stuck += held[i] >= 0;
	fprintf(stderr, "fakebus: sleeping after %ld ms (%d inhibitors still held)\n", ms() - t0, stuck);
	nheld = 0;
	sleep(2);
	sd_bus_emit_signal(b, "/org/freedesktop/login1", "org.freedesktop.login1.Manager", "PrepareForSleep", "b", 0);
	fprintf(stderr, "fakebus: awake\n");
	return 1;
}

static char active[32] = "balanced", power_key[32] = "poweroff";

static int can(sd_bus_message *m, void *u, sd_bus_error *e) { return sd_bus_reply_method_return(m, "s", (const char *)u); }
static int prop_str(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *reply, void *u, sd_bus_error *e)
{ return sd_bus_message_append(reply, "s", (const char *)u); }
static int set_active(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *v, void *u, sd_bus_error *e)
{
	const char *s; int r = sd_bus_message_read(v, "s", &s); if (r < 0) return r;
	snprintf(active, sizeof active, "%s", s);
	fprintf(stderr, "fakebus: profile set to %s\n", s);
	return sd_bus_emit_properties_changed(b, path, iface, "ActiveProfile", NULL);
}
static int profiles(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *reply, void *u, sd_bus_error *e)
{
	const char *names[] = {"power-saver", "balanced", "performance"};
	sd_bus_message_open_container(reply, 'a', "a{sv}");
	for (int i = 0; i < 3; i++)
		sd_bus_message_append(reply, "a{sv}", 2, "Profile", "s", names[i], "Driver", "s", "placeholder");
	return sd_bus_message_close_container(reply);
}
static const sd_bus_vtable login_vt[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_METHOD_WITH_OFFSET("CanSuspend", "", "s", can, 0, 0),
	SD_BUS_PROPERTY("HandlePowerKey", "s", prop_str, 0, SD_BUS_VTABLE_PROPERTY_CONST),
	SD_BUS_VTABLE_END};
static const sd_bus_vtable ppd_vt[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_WRITABLE_PROPERTY("ActiveProfile", "s", prop_str, set_active, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
	SD_BUS_PROPERTY("Profiles", "aa{sv}", profiles, 0, SD_BUS_VTABLE_PROPERTY_CONST),
	SD_BUS_VTABLE_END};

/* userdata trick: property getters get the string through userdata */
static int g_suspend(sd_bus_message *m, void *u, sd_bus_error *e) { return sd_bus_reply_method_return(m, "s", "yes"); }
static int g_hib(sd_bus_message *m, void *u, sd_bus_error *e) { return sd_bus_reply_method_return(m, "s", "na"); }
static int g_str(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *reply, void *u, sd_bus_error *e)
{
	if (!strcmp(prop, "HandlePowerKey")) {
		char pk[512]; snprintf(pk, sizeof pk, "%s/fake-powerkey", run_dir());
		FILE *f = fopen(pk, "r");
		if (f) { if (fscanf(f, "%31s", power_key) != 1) {} fclose(f); } else strcpy(power_key, "poweroff");
		return sd_bus_message_append(reply, "s", power_key);
	}
	if (!strcmp(prop, "ActiveProfile")) return sd_bus_message_append(reply, "s", active);
	return sd_bus_message_append(reply, "s", "suspend");
}
static const sd_bus_vtable login2[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_METHOD("CanSuspend", "", "s", g_suspend, 0),
	SD_BUS_METHOD("CanHibernate", "", "s", g_hib, 0),
	SD_BUS_METHOD("CanHybridSleep", "", "s", g_hib, 0),
	SD_BUS_METHOD("Inhibit", "ssss", "h", inhibit, 0),
	SD_BUS_METHOD("Suspend", "b", "", suspend, 0),
	SD_BUS_PROPERTY("HandlePowerKey", "s", g_str, 0, 0),
	SD_BUS_PROPERTY("HandleSuspendKey", "s", g_str, 0, 0),
	SD_BUS_PROPERTY("HandleLidSwitch", "s", g_str, 0, 0),
	SD_BUS_VTABLE_END};
static const sd_bus_vtable ppd2[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_WRITABLE_PROPERTY("ActiveProfile", "s", g_str, set_active, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
	SD_BUS_PROPERTY("Profiles", "aa{sv}", profiles, 0, SD_BUS_VTABLE_PROPERTY_CONST),
	SD_BUS_VTABLE_END};

int main(int argc, char **argv)
{
	(void)login_vt; (void)ppd_vt;
	sd_bus *b;
	if (sd_bus_open_system(&b) < 0) { fprintf(stderr, "no bus\n"); return 1; }
	sd_bus_add_object_vtable(b, NULL, "/org/freedesktop/login1", "org.freedesktop.login1.Manager", login2, NULL);
	sd_bus_request_name(b, "org.freedesktop.login1", 0);
	if (argc < 2 || strcmp(argv[1], "noppd")) {
		sd_bus_add_object_vtable(b, NULL, "/net/hadess/PowerProfiles", "net.hadess.PowerProfiles", ppd2, NULL);
		sd_bus_request_name(b, "net.hadess.PowerProfiles", 0);
	}
	fprintf(stderr, "fakebus: ready\n");
	for (;;) {
		int r = sd_bus_process(b, NULL);
		if (r < 0) return 1;
		if (r == 0) sd_bus_wait(b, (uint64_t)-1);
	}
}
