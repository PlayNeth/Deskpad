/* UDisks2: what it says of the disks (read whole whenever it says something changed: there's little of it), and
 * what it's asked to do. */
#define _GNU_SOURCE
#include "disks.h"
#include "bus.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UD "org.freedesktop.UDisks2"
#define UD_ROOT "/org/freedesktop/UDisks2"
#define MAX_DRIVES 64
#define MAX_BLOCKS 512
#define LONG_WAIT (24 * 3600)   /* (zeroing a big disk, checking one) */

static Drive drives[MAX_DRIVES];
static Block blocks[MAX_BLOCKS];
static int ndrives, nblocks;
static void (*changed_cb)(void);
static sd_bus_slot *slots[3];
static int refresh_pending;

/* ---------- reading ---------- */

typedef struct {
	char kind;   /* 's' text, 'n' a number, 'b', 'd'; 0: something else (skipped) */
	char s[PATH_MAX];
	uint64_t u;
	double d;
} Val;

/* a variant's value, whatever simple thing it is: text (s, o, ay, the first of aay, an as joined), a number
   (any width), a boolean, a double */
static int read_val(sd_bus_message *m, Val *v)
{
	char type;
	const char *c = NULL;
	v->kind = 0, v->s[0] = 0, v->u = 0, v->d = 0;
	if (sd_bus_message_peek_type(m, &type, &c) <= 0 || type != 'v' || !c)
		return -1;
	if (!strcmp(c, "s") || !strcmp(c, "o")) {
		const char *s = NULL;
		if (sd_bus_message_read(m, "v", c, &s) < 0)
			return -1;
		snprintf(v->s, sizeof v->s, "%s", s ? s : "");
		v->kind = 's';
	} else if (!strcmp(c, "ay")) {
		const void *p = NULL;
		size_t len = 0;
		if (sd_bus_message_enter_container(m, 'v', "ay") < 0 || sd_bus_message_read_array(m, 'y', &p, &len) < 0)
			return -1;
		snprintf(v->s, sizeof v->s, "%.*s", p ? (int)strnlen(p, len) : 0, p ? (const char *)p : "");
		v->kind = 's';
		return sd_bus_message_exit_container(m) < 0 ? -1 : 0;
	} else if (!strcmp(c, "aay")) {
		if (sd_bus_message_enter_container(m, 'v', "aay") < 0 || sd_bus_message_enter_container(m, 'a', "ay") < 0)
			return -1;
		const void *p;
		size_t len;
		while (sd_bus_message_read_array(m, 'y', &p, &len) > 0)
			if (!*v->s && p)
				snprintf(v->s, sizeof v->s, "%.*s", (int)strnlen(p, len), (const char *)p);
		v->kind = 's';
		sd_bus_message_exit_container(m);
		return sd_bus_message_exit_container(m) < 0 ? -1 : 0;
	} else if (!strcmp(c, "as")) {
		if (sd_bus_message_enter_container(m, 'v', "as") < 0 || sd_bus_message_enter_container(m, 'a', "s") < 0)
			return -1;
		const char *s;
		size_t k = 0;
		while (sd_bus_message_read(m, "s", &s) > 0)
			if (k < sizeof v->s - 1)
				k += (size_t)snprintf(v->s + k, sizeof v->s - k, "%s%s", k ? ", " : "", s);
		v->kind = 's';
		sd_bus_message_exit_container(m);
		return sd_bus_message_exit_container(m) < 0 ? -1 : 0;
	} else if (!strcmp(c, "b")) {
		int b = 0;
		if (sd_bus_message_read(m, "v", "b", &b) < 0)
			return -1;
		v->u = b != 0, v->kind = 'b';
	} else if (!strcmp(c, "d")) {
		if (sd_bus_message_read(m, "v", "d", &v->d) < 0)
			return -1;
		v->kind = 'd';
	} else if (strlen(c) == 1 && strchr("ytxuiqn", *c)) {
		union { uint8_t y; uint16_t q; int16_t n; uint32_t u; int32_t i; uint64_t t; int64_t x; } n = {0};
		if (sd_bus_message_read(m, "v", c, &n) < 0)
			return -1;
		switch (*c) {
		case 'y': v->u = n.y; break;
		case 'q': v->u = n.q; break;
		case 'n': v->u = (uint64_t)(int64_t)n.n; break;
		case 'u': v->u = n.u; break;
		case 'i': v->u = (uint64_t)(int64_t)n.i; break;
		default: v->u = n.t;
		}
		v->kind = 'n';
	} else
		return sd_bus_message_skip(m, "v") < 0 ? -1 : 0;
	return 0;
}

/* (cut to fit: a name longer than its field would be no disk's) */
static void take(char *dst, size_t n, const char *src)
{
	size_t l = strnlen(src, n - 1);
	memcpy(dst, src, l);
	dst[l] = 0;
}
#define TEXT(field) take(field, sizeof field, v.s)
#define IS(name) (!strcmp(k, name))

static void drive_prop(Drive *d, const char *iface, const char *k, const Val v)
{
	if (!strcmp(iface, UD ".Drive")) {
		if (IS("Vendor")) TEXT(d->vendor);
		else if (IS("Model")) TEXT(d->model);
		else if (IS("Serial")) TEXT(d->serial);
		else if (IS("Revision")) TEXT(d->revision);
		else if (IS("ConnectionBus")) TEXT(d->bus);
		else if (IS("Size")) d->size = v.u;
		else if (IS("RotationRate")) d->rotation = (int)(int64_t)v.u;
		else if (IS("Removable")) d->removable = (int)v.u;
		else if (IS("MediaAvailable")) d->media_available = (int)v.u;
		else if (IS("Optical")) d->optical = (int)v.u;
	} else if (!strcmp(iface, UD ".Drive.Ata")) {
		d->ata = 1;
		if (IS("SmartSupported")) d->smart_supported = (int)v.u;
		else if (IS("SmartEnabled")) d->smart_enabled = (int)v.u;
		else if (IS("SmartUpdated")) d->smart_updated = v.u;
		else if (IS("SmartFailing")) d->failing = (int)v.u;
		else if (IS("SmartPowerOnSeconds")) d->power_on_s = v.u;
		else if (IS("SmartTemperature")) d->temp_k = v.d;
		else if (IS("SmartNumAttributesFailing")) d->nfailing = (int)(int64_t)v.u;
		else if (IS("SmartNumAttributesFailedInThePast")) d->nfailed_past = (int)(int64_t)v.u;
		else if (IS("SmartNumBadSectors")) d->bad_sectors = (int64_t)v.u;
	} else if (!strcmp(iface, UD ".NVMe.Controller")) {
		d->nvme = 1;
		if (IS("SmartUpdated")) d->nv_updated = v.u;
		else if (IS("SmartPowerOnHours")) d->nv_hours = v.u;
		else if (IS("SmartTemperature")) d->nv_temp_k = (int)v.u;
		else if (IS("SmartCriticalWarning")) TEXT(d->nv_warning);
		else if (IS("NVMeRevision")) TEXT(d->nv_rev);
	}
}

static void block_prop(Block *b, const char *iface, const char *k, const Val v)
{
	if (!strcmp(iface, UD ".Block")) {
		if (IS("Device")) TEXT(b->device);
		else if (IS("Drive")) TEXT(b->drive);
		else if (IS("IdUsage")) TEXT(b->usage);
		else if (IS("IdType")) TEXT(b->fstype);
		else if (IS("IdVersion")) TEXT(b->fsver);
		else if (IS("IdLabel")) TEXT(b->label);
		else if (IS("IdUUID")) TEXT(b->uuid);
		else if (IS("CryptoBackingDevice")) TEXT(b->crypto);
		else if (IS("Size")) b->size = v.u;
		else if (IS("ReadOnly")) b->ro = (int)v.u;
		else if (IS("HintIgnore")) b->hint_ignore = (int)v.u;
	} else if (!strcmp(iface, UD ".PartitionTable")) {
		b->has_table = 1;
		if (IS("Type")) TEXT(b->table_type);
	} else if (!strcmp(iface, UD ".Partition")) {
		b->has_part = 1;
		if (IS("Number")) b->number = (unsigned)v.u;
		else if (IS("Type")) TEXT(b->ptype);
		else if (IS("Table")) TEXT(b->table);
		else if (IS("Offset")) b->offset = v.u;
		else if (IS("Size")) b->psize = v.u;
		else if (IS("IsContainer")) b->container = (int)v.u;
		else if (IS("IsContained")) b->contained = (int)v.u;
	} else if (!strcmp(iface, UD ".Filesystem")) {
		b->has_fs = 1;
		if (IS("MountPoints")) TEXT(b->mount);
	} else if (!strcmp(iface, UD ".Swapspace"))
		b->has_swap = 1;
}

/* one object's interfaces (a{sa{sv}}) into a drive or a block, by its path */
static int read_object(sd_bus_message *m, const char *path)
{
	Drive *d = NULL;
	Block *b = NULL;
	if (!strncmp(path, UD_ROOT "/drives/", sizeof UD_ROOT "/drives/" - 1) && ndrives < MAX_DRIVES) {
		d = &drives[ndrives++];
		memset(d, 0, sizeof *d);
		d->rotation = -1;
		snprintf(d->path, sizeof d->path, "%s", path);
	} else if (!strncmp(path, UD_ROOT "/block_devices/", sizeof UD_ROOT "/block_devices/" - 1) && nblocks < MAX_BLOCKS) {
		b = &blocks[nblocks++];
		memset(b, 0, sizeof *b);
		snprintf(b->path, sizeof b->path, "%s", path);
	}
	if (sd_bus_message_enter_container(m, 'a', "{sa{sv}}") < 0)
		return -1;
	while (sd_bus_message_enter_container(m, 'e', "sa{sv}") > 0) {
		const char *iface = NULL;
		if (sd_bus_message_read(m, "s", &iface) < 0 || sd_bus_message_enter_container(m, 'a', "{sv}") < 0)
			return -1;
		if (d && !strcmp(iface, UD ".Drive.Ata"))
			d->ata = 1;
		if (d && !strcmp(iface, UD ".NVMe.Controller"))
			d->nvme = 1;
		if (b)
			block_prop(b, iface, "", (Val){0});   /* (an interface with no properties wanted still counts) */
		while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
			const char *k = NULL;
			Val v;
			if (sd_bus_message_read(m, "s", &k) < 0 || read_val(m, &v) < 0)
				return -1;
			if (d)
				drive_prop(d, iface, k, v);
			else if (b)
				block_prop(b, iface, k, v);
			sd_bus_message_exit_container(m);
		}
		sd_bus_message_exit_container(m);
		sd_bus_message_exit_container(m);
	}
	return sd_bus_message_exit_container(m);
}

static int by_device(const void *a, const void *b)
{
	const Block *x = a, *y = b;
	/* (sda before sdb, sda2 before sda10: by length first only among the same disk's) */
	size_t lx = strcspn(x->device, "0123456789"), ly = strcspn(y->device, "0123456789");
	int c = strncmp(x->device, y->device, lx < ly ? lx : ly);
	if (c || lx != ly)
		return c ? c : (int)lx - (int)ly;
	return atoi(x->device + lx) - atoi(y->device + ly) ? atoi(x->device + lx) - atoi(y->device + ly)
	                                                   : strcmp(x->device, y->device);
}

/* a partition's size is the kernel's: UDisks may not have noticed yet that it changed */
static void kernel_sizes(void)
{
	for (int i = 0; i < nblocks; i++) {
		Block *b = &blocks[i];
		char p[200];
		unsigned long long n = 0;
		if (!b->has_part || b->container)
			continue;
		snprintf(p, sizeof p, "/sys/class/block/%.60s/size", path_name(b->device));
		FILE *f = fopen(p, "r");
		if (f) {
			if (fscanf(f, "%llu", &n) == 1 && n)
				b->size = b->psize = n * 512;
			fclose(f);
		}
	}
}

static int load(void)
{
	sd_bus *bus = bus_system();
	sd_bus_message *reply = NULL;
	if (!bus || sd_bus_call_method(bus, UD, UD_ROOT, "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", NULL,
	                               &reply, "") < 0) {
		bus_kick();
		return -1;
	}
	ndrives = nblocks = 0;
	if (sd_bus_message_enter_container(reply, 'a', "{oa{sa{sv}}}") > 0)
		while (sd_bus_message_enter_container(reply, 'e', "oa{sa{sv}}") > 0) {
			const char *path = NULL;
			if (sd_bus_message_read(reply, "o", &path) < 0 || read_object(reply, path) < 0)
				break;
			sd_bus_message_exit_container(reply);
		}
	sd_bus_message_unref(reply);
	kernel_sizes();
	qsort(blocks, (size_t)nblocks, sizeof *blocks, by_device);
	bus_kick();
	return 0;
}

static void refresh_now(void *arg)
{
	(void)arg;
	refresh_pending = 0;
	load();
	if (changed_cb)
		changed_cb();
}

void ud_refresh(void)
{
	ui_timer_cancel(refresh_now, NULL);
	refresh_now(NULL);
}

/* (its signals come in bursts: one read for the lot) */
static int on_signal(sd_bus_message *m, void *userdata, sd_bus_error *err)
{
	(void)m, (void)userdata, (void)err;
	if (!refresh_pending) {
		refresh_pending = 1;
		ui_timer(200, refresh_now, NULL);
	}
	return 0;
}

int ud_init(void (*changed)(void))
{
	changed_cb = changed;
	sd_bus *b = bus_system();
	if (!b || load() < 0)
		return -1;
	sd_bus_match_signal(b, &slots[0], UD, UD_ROOT, "org.freedesktop.DBus.ObjectManager", "InterfacesAdded", on_signal,
	                    NULL);
	sd_bus_match_signal(b, &slots[1], UD, UD_ROOT, "org.freedesktop.DBus.ObjectManager", "InterfacesRemoved", on_signal,
	                    NULL);
	sd_bus_match_signal(b, &slots[2], UD, NULL, "org.freedesktop.DBus.Properties", "PropertiesChanged", on_signal, NULL);
	bus_kick();
	return 0;
}

int ud_drives(const Drive **out)
{
	*out = drives;
	return ndrives;
}

int ud_blocks(const Block **out)
{
	*out = blocks;
	return nblocks;
}

const Drive *ud_drive(const char *path)
{
	for (int i = 0; path && i < ndrives; i++)
		if (!strcmp(drives[i].path, path))
			return &drives[i];
	return NULL;
}

const Block *ud_block(const char *path)
{
	for (int i = 0; path && i < nblocks; i++)
		if (!strcmp(blocks[i].path, path))
			return &blocks[i];
	return NULL;
}

/* ---------- asking ---------- */

/* a method call begun: its plain arguments are appended by the caller, then its options (a{sv}) by opts_* */
static sd_bus_message *call(const char *path, const char *iface, const char *method)
{
	return bus_new_call(UD, path, iface, method);
}

static void opts_open(sd_bus_message *m)
{
	sd_bus_message_open_container(m, 'a', "{sv}");
}

static void opt_s(sd_bus_message *m, const char *k, const char *v)
{
	sd_bus_message_append(m, "{sv}", k, "s", v);
}

static void opt_b(sd_bus_message *m, const char *k, int v)
{
	sd_bus_message_append(m, "{sv}", k, "b", v);
}

static int send(sd_bus_message *m, int seconds, UdDone done, void *arg)
{
	if (!m)
		return -1;
	sd_bus_message_close_container(m);
	return bus_send_async_for(m, seconds, done, arg);
}

int ud_mount(const char *block, UdDone done, void *arg)
{
	sd_bus_message *m = call(block, UD ".Filesystem", "Mount");
	if (m)
		opts_open(m);
	return send(m, 120, done, arg);
}

int ud_unmount(const char *block, UdDone done, void *arg)
{
	sd_bus_message *m = call(block, UD ".Filesystem", "Unmount");
	if (m)
		opts_open(m);
	return send(m, 120, done, arg);
}

/* what making a file system takes: its label, the files given to who asked (where files have owners), the
   partition's type set to match */
static void format_opts(sd_bus_message *m, const char *type, const char *label, int quick)
{
	opts_open(m);
	if (strcmp(type, "gpt") && strcmp(type, "dos") && strcmp(type, "empty")) {
		if (label && *label)
			opt_s(m, "label", label);
		opt_b(m, "take-ownership", 1);
		opt_b(m, "update-partition-type", 1);
	}
	if (!quick)
		opt_s(m, "erase", "zero");
}

int ud_format(const char *block, const char *type, const char *label, int quick, UdDone done, void *arg)
{
	sd_bus_message *m = call(block, UD ".Block", "Format");
	if (m) {
		sd_bus_message_append(m, "s", type);
		format_opts(m, type, label, quick);
		opt_b(m, "tear-down", 1);
	}
	return send(m, LONG_WAIT, done, arg);
}

int ud_create(const char *table, uint64_t offset, uint64_t size, const char *kind, const char *fstype,
              const char *label, UdDone done, void *arg)
{
	int fs = fstype && *fstype;
	sd_bus_message *m = call(table, UD ".PartitionTable", fs ? "CreatePartitionAndFormat" : "CreatePartition");
	if (m) {
		sd_bus_message_append(m, "ttss", offset, size, "", "");
		opts_open(m);
		if (kind && *kind)
			opt_s(m, "partition-type", kind);
		if (fs) {
			sd_bus_message_close_container(m);
			sd_bus_message_append(m, "s", fstype);
			format_opts(m, fstype, label, 1);
		}
	}
	return send(m, LONG_WAIT, done, arg);
}

int ud_delete(const char *block, UdDone done, void *arg)
{
	sd_bus_message *m = call(block, UD ".Partition", "Delete");
	if (m) {
		opts_open(m);
		opt_b(m, "tear-down", 1);
	}
	return send(m, 300, done, arg);
}

int ud_set_label(const char *block, const char *label, UdDone done, void *arg)
{
	sd_bus_message *m = call(block, UD ".Filesystem", "SetLabel");
	if (m) {
		sd_bus_message_append(m, "s", label);
		opts_open(m);
	}
	return send(m, 300, done, arg);
}

int ud_part_resize(const char *block, uint64_t size, UdDone done, void *arg)
{
	sd_bus_message *m = call(block, UD ".Partition", "Resize");
	if (m) {
		sd_bus_message_append(m, "t", size);
		opts_open(m);
	}
	return send(m, 600, done, arg);
}

int ud_rescan(const char *block, UdDone done, void *arg)
{
	sd_bus_message *m = call(block, UD ".Block", "Rescan");
	if (m)
		opts_open(m);
	return send(m, 60, done, arg);
}

int ud_fs_resize(const char *block, uint64_t size, UdDone done, void *arg)
{
	sd_bus_message *m = call(block, UD ".Filesystem", "Resize");
	if (m) {
		sd_bus_message_append(m, "t", size);
		opts_open(m);
	}
	return send(m, LONG_WAIT, done, arg);
}

/* Check and Repair answer a boolean: the answer read here, then handed on as ud_check says */
typedef struct { UdDone done; void *arg; } Verdict;

static int verdict(sd_bus_message *m, void *userdata, sd_bus_error *err)
{
	(void)err;
	Verdict *v = userdata;
	const sd_bus_error *e = sd_bus_message_get_error(m);
	int good = 0;
	if (e)
		v->done(e->message ? e->message : e->name, v->arg);
	else if (sd_bus_message_read(m, "b", &good) < 0)
		v->done("?", v->arg);
	else
		v->done(good ? NULL : "", v->arg);
	free(v);
	return 1;
}

static int ask_verdict(const char *block, const char *method, UdDone done, void *arg)
{
	sd_bus_message *m = call(block, UD ".Filesystem", method);
	Verdict *v = m ? calloc(1, sizeof *v) : NULL;
	int r = -1;
	if (v) {
		v->done = done, v->arg = arg;
		opts_open(m);
		sd_bus_message_close_container(m);
		r = sd_bus_call_async(sd_bus_message_get_bus(m), NULL, m, verdict, v, (uint64_t)LONG_WAIT * 1000000ull);
		if (r < 0)
			free(v);
	}
	if (m)
		sd_bus_message_unref(m);
	bus_kick();
	return r < 0 ? -1 : 0;
}

int ud_check(const char *block, UdDone done, void *arg)
{
	return ask_verdict(block, "Check", done, arg);
}

int ud_repair(const char *block, UdDone done, void *arg)
{
	return ask_verdict(block, "Repair", done, arg);
}

int ud_fs_types(const char *ids[], const char *names[], int max)
{
	static const struct { const char *id, *name; } known[] = {
	    {"ext4", "ext4"}, {"vfat", "FAT32"}, {"exfat", "exFAT"}, {"ntfs", "NTFS"},
	    {"btrfs", "Btrfs"}, {"xfs", "XFS"}, {"f2fs", "F2FS"},
	};
	sd_bus *bus = bus_system();
	int n = 0, answered = 0;
	for (size_t i = 0; bus && i < sizeof known / sizeof *known && n < max; i++) {
		sd_bus_message *reply = NULL;
		int ok = 0;
		const char *missing = NULL;
		if (sd_bus_call_method(bus, UD, UD_ROOT "/Manager", UD ".Manager", "CanFormat", NULL, &reply, "s",
		                       known[i].id) >= 0)
			answered = 1, sd_bus_message_read(reply, "(bs)", &ok, &missing);
		sd_bus_message_unref(reply);
		if (ok)
			ids[n] = known[i].id, names[n++] = known[i].name;
	}
	bus_kick();
	return answered ? n : -1;
}

int ud_can_resize(const char *fstype)
{
	sd_bus *bus = bus_system();
	sd_bus_message *reply = NULL;
	int ok = 0, r = 0;
	uint64_t mode = 0;
	const char *missing = NULL;
	if (bus && *fstype &&
	    sd_bus_call_method(bus, UD, UD_ROOT "/Manager", UD ".Manager", "CanResize", NULL, &reply, "s", fstype) >= 0 &&
	    sd_bus_message_read(reply, "(bts)", &ok, &mode, &missing) >= 0 && ok) {
		/* (libblockdev's: offline shrink 2, offline grow 4, online shrink 8, online grow 16) */
		r = (int)(mode >> 1 & 15);
	}
	sd_bus_message_unref(reply);
	bus_kick();
	return r;
}

/* ---------- S.M.A.R.T. ---------- */

static const char *smart_iface(const Drive *d)
{
	return d->nvme ? UD ".NVMe.Controller" : UD ".Drive.Ata";
}

int ud_smart_update(const Drive *d, UdDone done, void *arg)
{
	sd_bus_message *m = call(d->path, smart_iface(d), "SmartUpdate");
	if (m)
		opts_open(m);
	return send(m, 120, done, arg);
}

int ud_ata_attrs(const Drive *d, AtaAttr *out, int max)
{
	sd_bus *bus = bus_system();
	sd_bus_message *reply = NULL;
	int n = -1;
	if (bus && sd_bus_call_method(bus, UD, d->path, UD ".Drive.Ata", "SmartGetAttributes", NULL, &reply, "a{sv}", 0) >= 0 &&
	    sd_bus_message_enter_container(reply, 'a', "(ysqiiixia{sv})") >= 0) {
		n = 0;
		while (n < max && sd_bus_message_enter_container(reply, 'r', "ysqiiixia{sv}") > 0) {
			uint8_t id = 0;
			const char *name = NULL;
			uint16_t flags = 0;
			int32_t value = 0, worst = 0, thr = 0, unit = 0;
			int64_t pretty = 0;
			if (sd_bus_message_read(reply, "ysqiiixi", &id, &name, &flags, &value, &worst, &thr, &pretty, &unit) < 0 ||
			    sd_bus_message_skip(reply, "a{sv}") < 0)
				break;
			AtaAttr *a = &out[n++];
			a->id = id, a->flags = flags, a->value = value, a->worst = worst, a->threshold = thr, a->unit = unit;
			a->pretty = pretty;
			snprintf(a->name, sizeof a->name, "%s", name ? name : "");
			sd_bus_message_exit_container(reply);
		}
	}
	sd_bus_message_unref(reply);
	bus_kick();
	return n;
}

int ud_nvme_attrs(const Drive *d, NvmeSmart *out)
{
	sd_bus *bus = bus_system();
	sd_bus_message *reply = NULL;
	memset(out, 0, sizeof *out);
	if (bus && sd_bus_call_method(bus, UD, d->path, UD ".NVMe.Controller", "SmartGetAttributes", NULL, &reply, "a{sv}",
	                              0) >= 0 &&
	    sd_bus_message_enter_container(reply, 'a', "{sv}") >= 0) {
		out->ok = 1;
		while (sd_bus_message_enter_container(reply, 'e', "sv") > 0) {
			const char *k = NULL;
			Val v;
			if (sd_bus_message_read(reply, "s", &k) < 0 || read_val(reply, &v) < 0)
				break;
			if (IS("avail_spare")) out->avail_spare = (int)v.u;
			else if (IS("spare_thresh")) out->spare_thresh = (int)v.u;
			else if (IS("percent_used")) out->percent_used = (int)v.u;
			else if (IS("wctemp")) out->wctemp = (int)v.u;
			else if (IS("cctemp")) out->cctemp = (int)v.u;
			else if (IS("total_data_read")) out->data_read = v.u;
			else if (IS("total_data_written")) out->data_written = v.u;
			else if (IS("ctrl_busy_time")) out->busy_time = v.u;
			else if (IS("power_cycles")) out->power_cycles = v.u;
			else if (IS("unsafe_shutdowns")) out->unsafe_shutdowns = v.u;
			else if (IS("media_errors")) out->media_errors = v.u;
			else if (IS("num_err_log_entries")) out->err_log_entries = v.u;
			else if (IS("warning_temp_time")) out->warning_temp_time = v.u;
			else if (IS("critical_temp_time")) out->critical_temp_time = v.u;
			sd_bus_message_exit_container(reply);
		}
	}
	sd_bus_message_unref(reply);
	bus_kick();
	return out->ok ? 0 : -1;
}
