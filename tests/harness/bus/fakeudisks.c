/* fakeudisks: UDisks2 on the private bus: an internal disk (sda2, mounted on /), a USB stick (sdb1
   "KINGSTON", not mounted) and an empty CD drive. SIGUSR1 plugs the stick back in after it was removed. */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <systemd/sd-bus.h>

/* (where its files go: the folder FAKE_RUN names, bus.sh's; /tmp without it) */
static const char *run_dir(void) { const char *d = getenv("FAKE_RUN"); return d && *d ? d : "/tmp"; }
typedef struct { const char *dev, *label, *drive; char mount[256]; int system; uint64_t size; } Blk;
typedef struct { const char *model; int removable, ejectable, poweroff, media_removable, media, optical; } Drv;
static Blk sda2 = {"/dev/sda2", "", "/org/freedesktop/UDisks2/drives/disk0", "/", 1, 500107862016ull};
static Blk sr0 = {"/dev/sr0", "", "/org/freedesktop/UDisks2/drives/cd", "", 0, 0};
static Blk sdb1 = {"/dev/sdb1", "KINGSTON", "/org/freedesktop/UDisks2/drives/usb", "", 0, 15502147584ull};
static Drv disk0 = {"Samsung SSD", 0, 0, 0, 0, 1, 0}, usb = {"DataTraveler", 1, 1, 1, 1, 1, 0}, cd = {"DVD-RW", 1, 1, 0, 1, 0, 1};
static sd_bus *bus;
static sd_bus_slot *usb_slots[3];
static volatile sig_atomic_t plug;

static int bget(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *r, void *u, sd_bus_error *e)
{
	Blk *k = u;
	if (!strcmp(prop, "PreferredDevice") || !strcmp(prop, "Device"))
		return sd_bus_message_append_array(r, 'y', k->dev, strlen(k->dev) + 1);
	if (!strcmp(prop, "IdLabel")) return sd_bus_message_append(r, "s", k->label);
	if (!strcmp(prop, "IdType")) return sd_bus_message_append(r, "s", "ext4");
	if (!strcmp(prop, "IdUsage")) return sd_bus_message_append(r, "s", "filesystem");
	if (!strcmp(prop, "HintName") || !strcmp(prop, "HintIconName")) return sd_bus_message_append(r, "s", "");
	if (!strcmp(prop, "Drive")) return sd_bus_message_append(r, "o", k->drive);
	if (!strcmp(prop, "HintIgnore")) return sd_bus_message_append(r, "b", 0);
	if (!strcmp(prop, "HintSystem")) return sd_bus_message_append(r, "b", k->system);
	if (!strcmp(prop, "Size")) return sd_bus_message_append(r, "t", k->size);
	if (!strcmp(prop, "MountPoints")) {
		sd_bus_message_open_container(r, 'a', "ay");
		if (*k->mount)
			sd_bus_message_append_array(r, 'y', k->mount, strlen(k->mount) + 1);
		return sd_bus_message_close_container(r);
	}
	return -EINVAL;
}
static int dget(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *r, void *u, sd_bus_error *e)
{
	Drv *d = u;
	if (!strcmp(prop, "Vendor")) return sd_bus_message_append(r, "s", "");
	if (!strcmp(prop, "Model")) return sd_bus_message_append(r, "s", d->model);
	int v = !strcmp(prop, "Removable") ? d->removable : !strcmp(prop, "Ejectable") ? d->ejectable : !strcmp(prop, "CanPowerOff") ? d->poweroff :
	        !strcmp(prop, "MediaRemovable") ? d->media_removable : !strcmp(prop, "MediaAvailable") ? d->media : d->optical;
	return sd_bus_message_append(r, "b", v);
}
static int mount(sd_bus_message *m, void *u, sd_bus_error *e)
{
	Blk *k = u;
	if (*k->mount) return sd_bus_error_set(e, "org.freedesktop.UDisks2.Error.AlreadyMounted", "Already mounted");
	char top[200]; snprintf(top, sizeof top, "%s/fakemnt", run_dir());
	snprintf(k->mount, sizeof k->mount, "%.180s/%.40s", top, *k->label ? k->label : "disk");
	mkdir(top, 0755); mkdir(k->mount, 0755);
	char f[300]; snprintf(f, sizeof f, "%s/README.txt", k->mount); FILE *o = fopen(f, "w"); if (o) { fputs("on the stick\n", o); fclose(o); }
	sd_bus_emit_properties_changed(bus, sd_bus_message_get_path(m), "org.freedesktop.UDisks2.Filesystem", "MountPoints", NULL);
	fprintf(stderr, "fakeudisks: mounted %s\n", k->mount);
	return sd_bus_reply_method_return(m, "s", k->mount);
}
static int unmount(sd_bus_message *m, void *u, sd_bus_error *e)
{
	Blk *k = u;
	if (!*k->mount) return sd_bus_error_set(e, "org.freedesktop.UDisks2.Error.NotMounted", "Not mounted");
	*k->mount = 0;
	sd_bus_emit_properties_changed(bus, sd_bus_message_get_path(m), "org.freedesktop.UDisks2.Filesystem", "MountPoints", NULL);
	fprintf(stderr, "fakeudisks: unmounted\n");
	return sd_bus_reply_method_return(m, "");
}
static void unplug(void)
{
	sd_bus_emit_interfaces_removed(bus, "/org/freedesktop/UDisks2/block_devices/sdb1", "org.freedesktop.UDisks2.Block", "org.freedesktop.UDisks2.Filesystem", NULL);
	sd_bus_emit_interfaces_removed(bus, "/org/freedesktop/UDisks2/drives/usb", "org.freedesktop.UDisks2.Drive", NULL);
	for (int i = 0; i < 3; i++) usb_slots[i] = sd_bus_slot_unref(usb_slots[i]);
	*sdb1.mount = 0;
}
static int eject(sd_bus_message *m, void *u, sd_bus_error *e)
{
	if (*sdb1.mount) return sd_bus_error_set(e, "org.freedesktop.UDisks2.Error.DeviceBusy", "Still mounted");
	fprintf(stderr, "fakeudisks: %s\n", sd_bus_message_get_member(m));
	sd_bus_reply_method_return(m, "");
	unplug();
	return 1;
}
static const sd_bus_vtable block_vt[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_PROPERTY("Device", "ay", bget, 0, 0), SD_BUS_PROPERTY("PreferredDevice", "ay", bget, 0, 0),
	SD_BUS_PROPERTY("IdLabel", "s", bget, 0, 0), SD_BUS_PROPERTY("IdType", "s", bget, 0, 0), SD_BUS_PROPERTY("IdUsage", "s", bget, 0, 0),
	SD_BUS_PROPERTY("HintName", "s", bget, 0, 0), SD_BUS_PROPERTY("HintIconName", "s", bget, 0, 0), SD_BUS_PROPERTY("Drive", "o", bget, 0, 0),
	SD_BUS_PROPERTY("HintIgnore", "b", bget, 0, 0), SD_BUS_PROPERTY("HintSystem", "b", bget, 0, 0), SD_BUS_PROPERTY("Size", "t", bget, 0, 0),
	SD_BUS_VTABLE_END};
static const sd_bus_vtable fs_vt[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_PROPERTY("MountPoints", "aay", bget, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
	SD_BUS_METHOD("Mount", "a{sv}", "s", mount, 0), SD_BUS_METHOD("Unmount", "a{sv}", "", unmount, 0),
	SD_BUS_VTABLE_END};
static const sd_bus_vtable drive_vt[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_PROPERTY("Vendor", "s", dget, 0, 0), SD_BUS_PROPERTY("Model", "s", dget, 0, 0),
	SD_BUS_PROPERTY("Removable", "b", dget, 0, 0), SD_BUS_PROPERTY("Ejectable", "b", dget, 0, 0), SD_BUS_PROPERTY("CanPowerOff", "b", dget, 0, 0),
	SD_BUS_PROPERTY("MediaRemovable", "b", dget, 0, 0), SD_BUS_PROPERTY("MediaAvailable", "b", dget, 0, 0), SD_BUS_PROPERTY("Optical", "b", dget, 0, 0),
	SD_BUS_METHOD("Eject", "a{sv}", "", eject, 0), SD_BUS_METHOD("PowerOff", "a{sv}", "", eject, 0),
	SD_BUS_VTABLE_END};
static void plug_in(int announce)
{
	sd_bus_add_object_vtable(bus, &usb_slots[0], "/org/freedesktop/UDisks2/drives/usb", "org.freedesktop.UDisks2.Drive", drive_vt, &usb);
	sd_bus_add_object_vtable(bus, &usb_slots[1], "/org/freedesktop/UDisks2/block_devices/sdb1", "org.freedesktop.UDisks2.Block", block_vt, &sdb1);
	sd_bus_add_object_vtable(bus, &usb_slots[2], "/org/freedesktop/UDisks2/block_devices/sdb1", "org.freedesktop.UDisks2.Filesystem", fs_vt, &sdb1);
	if (announce) {
		sd_bus_emit_interfaces_added(bus, "/org/freedesktop/UDisks2/drives/usb", "org.freedesktop.UDisks2.Drive", NULL);
		sd_bus_emit_interfaces_added(bus, "/org/freedesktop/UDisks2/block_devices/sdb1", "org.freedesktop.UDisks2.Block", "org.freedesktop.UDisks2.Filesystem", NULL);
	}
}
static void on_usr1(int s) { (void)s; plug = 1; }
int main(void)
{
	if (sd_bus_open_system(&bus) < 0) return 1;
	signal(SIGUSR1, on_usr1);
	sd_bus_add_object_manager(bus, NULL, "/org/freedesktop/UDisks2");
	sd_bus_add_object_vtable(bus, NULL, "/org/freedesktop/UDisks2/drives/disk0", "org.freedesktop.UDisks2.Drive", drive_vt, &disk0);
	sd_bus_add_object_vtable(bus, NULL, "/org/freedesktop/UDisks2/drives/cd", "org.freedesktop.UDisks2.Drive", drive_vt, &cd);
	sd_bus_add_object_vtable(bus, NULL, "/org/freedesktop/UDisks2/block_devices/sda2", "org.freedesktop.UDisks2.Block", block_vt, &sda2);
	sd_bus_add_object_vtable(bus, NULL, "/org/freedesktop/UDisks2/block_devices/sda2", "org.freedesktop.UDisks2.Filesystem", fs_vt, &sda2);
	sd_bus_add_object_vtable(bus, NULL, "/org/freedesktop/UDisks2/block_devices/sr0", "org.freedesktop.UDisks2.Block", block_vt, &sr0);
	plug_in(0);
	sd_bus_request_name(bus, "org.freedesktop.UDisks2", 0);
	fprintf(stderr, "fakeudisks: ready\n");
	for (;;) {
		if (plug) { plug = 0; if (!usb_slots[0]) { plug_in(1); fprintf(stderr, "fakeudisks: plugged in\n"); } }
		int r = sd_bus_process(bus, NULL);
		if (r < 0) return 1;
		if (r == 0) sd_bus_wait(bus, 200000);
	}
}
