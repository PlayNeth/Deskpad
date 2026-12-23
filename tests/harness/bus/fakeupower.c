/* fakeupower: org.freedesktop.UPower on the private test bus. Commands on the FIFO fakeupower.cmd (in $FAKE_RUN, or /tmp):
 *   set N PERCENT STATE   (N: 0 laptop battery, 1 DualSense, 2 mouse; STATE: UPower's 1 charging 2 discharging 4 full)
 *   add N / remove N */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <systemd/sd-bus.h>

typedef struct { const char *path, *model; uint32_t type; int supply; double pct; uint32_t state; int on; sd_bus_slot *slot; } D;
static D devs[3] = {
    {"/org/freedesktop/UPower/devices/battery_BAT0", "Laptop battery", 2, 1, 55, 2, 1, NULL},
    {"/org/freedesktop/UPower/devices/gaming_input_ps_controller_battery_a0o5ao1", "DualSense Wireless Controller", 12, 0, 60, 2, 1, NULL},
    {"/org/freedesktop/UPower/devices/mouse_dev_11", "MX Anywhere 3", 5, 0, 80, 2, 0, NULL},
};
static sd_bus *bus;

static int get(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *r, void *ud, sd_bus_error *e)
{
	D *d = ud;
	if (!strcmp(prop, "Type")) return sd_bus_message_append(r, "u", d->type);
	if (!strcmp(prop, "State")) return sd_bus_message_append(r, "u", d->state);
	if (!strcmp(prop, "Percentage")) return sd_bus_message_append(r, "d", d->pct);
	if (!strcmp(prop, "PowerSupply")) return sd_bus_message_append(r, "b", d->supply);
	if (!strcmp(prop, "IsPresent")) return sd_bus_message_append(r, "b", 1);
	if (!strcmp(prop, "Model")) return sd_bus_message_append(r, "s", d->model);
	return sd_bus_message_append(r, "s", "");
}

static const sd_bus_vtable dev_vt[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_PROPERTY("Type", "u", get, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
    SD_BUS_PROPERTY("State", "u", get, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
    SD_BUS_PROPERTY("Percentage", "d", get, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
    SD_BUS_PROPERTY("PowerSupply", "b", get, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
    SD_BUS_PROPERTY("IsPresent", "b", get, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
    SD_BUS_PROPERTY("Model", "s", get, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
    SD_BUS_VTABLE_END};

static int enumerate(sd_bus_message *m, void *ud, sd_bus_error *e)
{
	sd_bus_message *r;
	sd_bus_message_new_method_return(m, &r);
	sd_bus_message_open_container(r, 'a', "o");
	for (int i = 0; i < 3; i++)
		if (devs[i].on)
			sd_bus_message_append(r, "o", devs[i].path);
	sd_bus_message_close_container(r);
	sd_bus_send(NULL, r, NULL);
	sd_bus_message_unref(r);
	return 1;
}

static const sd_bus_vtable up_vt[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("EnumerateDevices", "", "ao", enumerate, 0),
    SD_BUS_SIGNAL("DeviceAdded", "o", 0),
    SD_BUS_SIGNAL("DeviceRemoved", "o", 0),
    SD_BUS_VTABLE_END};

static void publish(int i)
{
	sd_bus_add_object_vtable(bus, &devs[i].slot, devs[i].path, "org.freedesktop.UPower.Device", dev_vt, &devs[i]);
}

int main(void)
{
	if (sd_bus_open_system(&bus) < 0) return 1;
	sd_bus_add_object_vtable(bus, NULL, "/org/freedesktop/UPower", "org.freedesktop.UPower", up_vt, NULL);
	for (int i = 0; i < 3; i++)
		if (devs[i].on) publish(i);
	if (sd_bus_request_name(bus, "org.freedesktop.UPower", 0) < 0) return 1;
	const char *dir = getenv("FAKE_RUN");
	char cmd[512]; snprintf(cmd, sizeof cmd, "%s/fakeupower.cmd", dir && *dir ? dir : "/tmp");
	unlink(cmd);
	mkfifo(cmd, 0666);
	int fd = open(cmd, O_RDWR | O_NONBLOCK);
	char buf[256]; size_t have = 0;
	for (;;) {
		while (sd_bus_process(bus, NULL) > 0) ;
		struct pollfd p[2] = {{sd_bus_get_fd(bus), POLLIN, 0}, {fd, POLLIN, 0}};
		poll(p, 2, 1000);
		if (p[1].revents & POLLIN) {
			ssize_t k = read(fd, buf + have, sizeof buf - 1 - have);
			if (k > 0) have += (size_t)k;
			buf[have] = 0;
			char *nl;
			while ((nl = strchr(buf, '\n'))) {
				*nl = 0;
				int n, pct, st;
				if (sscanf(buf, "set %d %d %d", &n, &pct, &st) == 3 && n >= 0 && n < 3) {
					devs[n].pct = pct, devs[n].state = (uint32_t)st;
					if (devs[n].on)
						sd_bus_emit_properties_changed(bus, devs[n].path, "org.freedesktop.UPower.Device", "Percentage", "State", NULL);
				} else if (sscanf(buf, "add %d", &n) == 1 && n >= 0 && n < 3 && !devs[n].on) {
					devs[n].on = 1; publish(n);
					sd_bus_emit_signal(bus, "/org/freedesktop/UPower", "org.freedesktop.UPower", "DeviceAdded", "o", devs[n].path);
				} else if (sscanf(buf, "remove %d", &n) == 1 && n >= 0 && n < 3 && devs[n].on) {
					devs[n].on = 0; devs[n].slot = sd_bus_slot_unref(devs[n].slot);
					sd_bus_emit_signal(bus, "/org/freedesktop/UPower", "org.freedesktop.UPower", "DeviceRemoved", "o", devs[n].path);
				}
				fprintf(stderr, "fakeupower: %s\n", buf);
				memmove(buf, nl + 1, strlen(nl + 1) + 1);
				have = strlen(buf);
			}
		}
	}
}
