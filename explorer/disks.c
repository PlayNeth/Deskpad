/* The computer's disks, through UDisks2 on the system bus: what's plugged in (kept up to date as disks
 * come and go), mounting and unmounting, ejecting and powering off. UDisks asks polkit, which asks for a
 * password where it has to; nothing here runs as root.
 *
 * What UDisks says is kept as it says it (the objects and the properties wanted from them), and the list
 * of volumes is made from that whenever it changes: one per file system that isn't hidden (HintIgnore),
 * and one per removable drive with no disc or card in it (an empty CD drive, as My Computer showed). */
#define _GNU_SOURCE
#include "explorer.h"
#include "bus.h"

#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>

#define UD "org.freedesktop.UDisks2"
#define UD_BLOCK UD ".Block"
#define UD_FS UD ".Filesystem"
#define UD_DRIVE UD ".Drive"
#define MAX_OBJS 256

typedef struct {
	char path[256];
	int block, fs, drive;   /* (which of the interfaces it has) */
	/* Block */
	char device[64], label[128], fstype[32], usage[32], hint_name[128], drive_path[256], hint_icon[64];
	uint64_t size;
	int hint_ignore, hint_system;
	/* Filesystem */
	char mount[PATH_MAX];
	/* Drive */
	char vendor[64], model[128];
	int removable, ejectable, can_poweroff, media_available, media_removable, optical;
} Obj;

static Obj *objs[MAX_OBJS];
static int nobjs;
static Volume vols[MAX_VOLUMES];
static int nvols, ready, udisks_ok;
static void (*changed_cb)(void);
static sd_bus_slot *slots[3];

static Obj *obj_of(const char *path, int make)
{
	for (int i = 0; i < nobjs; i++)
		if (!strcmp(objs[i]->path, path))
			return objs[i];
	if (!make || nobjs == MAX_OBJS)
		return NULL;
	Obj *o = calloc(1, sizeof *o);
	if (!o)
		return NULL;
	snprintf(o->path, sizeof o->path, "%s", path);
	objs[nobjs++] = o;
	return o;
}

static void obj_drop(Obj *o)
{
	for (int i = 0; i < nobjs; i++)
		if (objs[i] == o) {
			free(o);
			objs[i] = objs[--nobjs];
			return;
		}
}

/* ---------- reading UDisks' messages ---------- */

/* a variant's value into a string (s, o, or ay: a byte string with its 0 at the end) */
static int read_text(sd_bus_message *m, char *out, size_t n)
{
	char type;
	const char *contents = NULL;
	if (sd_bus_message_peek_type(m, &type, &contents) <= 0 || type != 'v')
		return -1;
	if (!strcmp(contents, "s") || !strcmp(contents, "o")) {
		const char *s = NULL;
		if (sd_bus_message_read(m, "v", contents, &s) < 0)
			return -1;
		snprintf(out, n, "%s", s ? s : "");
		return 0;
	}
	if (!strcmp(contents, "ay")) {
		const void *p = NULL;
		size_t len = 0;
		if (sd_bus_message_enter_container(m, 'v', "ay") < 0 || sd_bus_message_read_array(m, 'y', &p, &len) < 0)
			return -1;
		snprintf(out, n, "%.*s", p && len ? (int)strnlen(p, len) : 0, p ? (const char *)p : "");
		return sd_bus_message_exit_container(m) < 0 ? -1 : 0;
	}
	return sd_bus_message_skip(m, "v") < 0 ? -1 : 1;
}

static int read_bool(sd_bus_message *m, int *out)
{
	int b = 0;
	if (sd_bus_message_read(m, "v", "b", &b) < 0)
		return sd_bus_message_skip(m, "v");
	*out = b != 0;
	return 0;
}

/* the first of the mount points (aay); "" when there's none */
static int read_mounts(sd_bus_message *m, char *out, size_t n)
{
	*out = 0;
	if (sd_bus_message_enter_container(m, 'v', "aay") < 0)
		return sd_bus_message_skip(m, "v");
	if (sd_bus_message_enter_container(m, 'a', "ay") < 0) {
		sd_bus_message_exit_container(m);
		return -1;
	}
	const void *p;
	size_t len;
	while (sd_bus_message_read_array(m, 'y', &p, &len) > 0)
		if (!*out)
			snprintf(out, n, "%.*s", p && len ? (int)strnlen(p, len) : 0, p ? (const char *)p : "");
	sd_bus_message_exit_container(m);
	return sd_bus_message_exit_container(m);
}

/* one interface's properties (a{sv}) into the object */
static int read_props(sd_bus_message *m, Obj *o, const char *iface)
{
	int blk = !strcmp(iface, UD_BLOCK), fs = !strcmp(iface, UD_FS), drv = !strcmp(iface, UD_DRIVE);
	if (sd_bus_message_enter_container(m, 'a', "{sv}") < 0)
		return -1;
	while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
		const char *k = NULL;
		int r = sd_bus_message_read(m, "s", &k);
		if (r < 0)
			return r;
		if (blk && !strcmp(k, "PreferredDevice"))
			r = read_text(m, o->device, sizeof o->device);
		else if (blk && !strcmp(k, "IdLabel"))
			r = read_text(m, o->label, sizeof o->label);
		else if (blk && !strcmp(k, "IdType"))
			r = read_text(m, o->fstype, sizeof o->fstype);
		else if (blk && !strcmp(k, "IdUsage"))
			r = read_text(m, o->usage, sizeof o->usage);
		else if (blk && !strcmp(k, "HintName"))
			r = read_text(m, o->hint_name, sizeof o->hint_name);
		else if (blk && !strcmp(k, "HintIconName"))
			r = read_text(m, o->hint_icon, sizeof o->hint_icon);
		else if (blk && !strcmp(k, "Drive"))
			r = read_text(m, o->drive_path, sizeof o->drive_path);
		else if (blk && !strcmp(k, "HintIgnore"))
			r = read_bool(m, &o->hint_ignore);
		else if (blk && !strcmp(k, "HintSystem"))
			r = read_bool(m, &o->hint_system);
		else if (blk && !strcmp(k, "Size")) {
			uint64_t v = 0;
			r = sd_bus_message_read(m, "v", "t", &v);
			if (r >= 0)
				o->size = v;
			else
				r = sd_bus_message_skip(m, "v");
		} else if (fs && !strcmp(k, "MountPoints"))
			r = read_mounts(m, o->mount, sizeof o->mount);
		else if (drv && !strcmp(k, "Vendor"))
			r = read_text(m, o->vendor, sizeof o->vendor);
		else if (drv && !strcmp(k, "Model"))
			r = read_text(m, o->model, sizeof o->model);
		else if (drv && !strcmp(k, "Removable"))
			r = read_bool(m, &o->removable);
		else if (drv && !strcmp(k, "Ejectable"))
			r = read_bool(m, &o->ejectable);
		else if (drv && !strcmp(k, "CanPowerOff"))
			r = read_bool(m, &o->can_poweroff);
		else if (drv && !strcmp(k, "MediaAvailable"))
			r = read_bool(m, &o->media_available);
		else if (drv && !strcmp(k, "MediaRemovable"))
			r = read_bool(m, &o->media_removable);
		else if (drv && !strcmp(k, "Optical"))
			r = read_bool(m, &o->optical);
		else
			r = sd_bus_message_skip(m, "v");
		if (r < 0)
			return r;
		sd_bus_message_exit_container(m);
	}
	return sd_bus_message_exit_container(m);
}

/* a{sa{sv}}: the interfaces an object has, with their properties */
static int read_ifaces(sd_bus_message *m, Obj *o)
{
	if (sd_bus_message_enter_container(m, 'a', "{sa{sv}}") < 0)
		return -1;
	while (sd_bus_message_enter_container(m, 'e', "sa{sv}") > 0) {
		const char *iface = NULL;
		if (sd_bus_message_read(m, "s", &iface) < 0)
			return -1;
		if (!strcmp(iface, UD_BLOCK))
			o->block = 1;
		else if (!strcmp(iface, UD_FS))
			o->fs = 1;
		else if (!strcmp(iface, UD_DRIVE))
			o->drive = 1;
		if (!strcmp(iface, UD_BLOCK) || !strcmp(iface, UD_FS) || !strcmp(iface, UD_DRIVE)) {
			if (read_props(m, o, iface) < 0)
				return -1;
		} else if (sd_bus_message_skip(m, "a{sv}") < 0)
			return -1;
		sd_bus_message_exit_container(m);
	}
	return sd_bus_message_exit_container(m);
}

/* ---------- the volumes ---------- */

static const char *short_dev(const char *dev)   /* "/dev/sdb1": "sdb1" */
{
	const char *s = strrchr(dev, '/');
	return s ? s + 1 : dev;
}

static int cmp_vol(const void *a, const void *b)
{
	const Volume *x = a, *y = b;
	if (x->mtp != y->mtp)   /* (disks first, then phones and portable players) */
		return x->mtp - y->mtp;
	if (x->removable != y->removable)   /* (the computer's own disks first, as My Computer listed them) */
		return x->removable - y->removable;
	return i18n_natural(*x->device ? x->device : x->name, *y->device ? y->device : y->name);
}

static void rebuild(void)
{
	nvols = 0;
	for (int i = 0; i < nobjs && nvols < MAX_VOLUMES; i++) {
		Obj *o = objs[i];
		Obj *d = *o->drive_path ? obj_of(o->drive_path, 0) : NULL;
		int empty_drive = o->drive && o->media_removable && !o->media_available;
		if (!(o->block && o->fs && !o->hint_ignore) && !empty_drive)
			continue;
		if (empty_drive)   /* (a file system on it after all, listed for itself: the drive's own entry is skipped) */
			for (int k = 0; k < nobjs; k++)
				if (objs[k]->block && objs[k]->fs && !strcmp(objs[k]->drive_path, o->path) && !objs[k]->hint_ignore) {
					empty_drive = 0;
					break;
				}
		if (o->drive && !empty_drive)
			continue;
		Volume *v = &vols[nvols++];
		memset(v, 0, sizeof *v);
		snprintf(v->obj, sizeof v->obj, "%s", o->path);
		if (empty_drive) {
			d = o;
			snprintf(v->drive, sizeof v->drive, "%s", o->path);
		} else {
			snprintf(v->drive, sizeof v->drive, "%s", o->drive_path);
			snprintf(v->device, sizeof v->device, "%.31s", short_dev(o->device));
			snprintf(v->mount, sizeof v->mount, "%s", o->mount);
			snprintf(v->fstype, sizeof v->fstype, "%s", o->fstype);
			v->size = o->size;
			v->mountable = 1;
		}
		v->removable = d && (d->removable || d->media_removable);
		v->optical = d && d->optical;
		v->ejectable = d && d->ejectable;
		v->can_poweroff = d && d->can_poweroff;
		v->empty = empty_drive;
		v->system = o->hint_system && !v->removable;
		const char *label = *o->hint_name ? o->hint_name : o->label;
		const char *kind = v->optical ? _("CD Drive") : v->removable ? _("Removable Disk") : _("Local Disk");
		/* "KINGSTON (sdb1)", "Local Disk (sda2)": the label, or what it is; the device, as Windows had the letter */
		if (*v->device)
			snprintf(v->name, sizeof v->name, "%s (%.31s)", *label ? label : kind, short_dev(o->device));
		else
			snprintf(v->name, sizeof v->name, "%s", *label ? label : kind);
		v->desc = kind;
		const char *ic = *o->hint_icon ? o->hint_icon : v->optical ? "drive-optical" :
		                 v->removable ? "drive-removable-media" : "drive-harddisk";
		snprintf(v->icon_buf, sizeof v->icon_buf, "%s", ic);
		v->icon = v->icon_buf;
	}
	if (nvols < MAX_VOLUMES)
		nvols += mtp_volumes(vols + nvols, MAX_VOLUMES - nvols);
	ready = udisks_ok || nvols > 0;
	qsort(vols, (size_t)nvols, sizeof *vols, cmp_vol);
	for (int i = 0; i < nvols; i++)   /* (moved by the sort: the icon's name is in each one's own buffer) */
		vols[i].icon = vols[i].icon_buf;
}

static void notify(void)
{
	rebuild();
	if (changed_cb)
		changed_cb();
}

static int on_added(sd_bus_message *m, void *u, sd_bus_error *e)
{
	(void)u, (void)e;
	const char *path = NULL;
	if (sd_bus_message_read(m, "o", &path) < 0)
		return 0;
	Obj *o = obj_of(path, 1);
	if (o) {
		read_ifaces(m, o);
		if (!o->block && !o->fs && !o->drive)   /* (jobs, the manager...: nothing kept of them) */
			obj_drop(o);
	}
	notify();
	return 0;
}

static int on_removed(sd_bus_message *m, void *u, sd_bus_error *e)
{
	(void)u, (void)e;
	const char *path = NULL, *iface;
	if (sd_bus_message_read(m, "o", &path) < 0)
		return 0;
	Obj *o = obj_of(path, 0);
	if (!o)
		return 0;
	if (sd_bus_message_enter_container(m, 'a', "s") > 0)
		while (sd_bus_message_read(m, "s", &iface) > 0) {
			if (!strcmp(iface, UD_BLOCK))
				o->block = 0;
			else if (!strcmp(iface, UD_FS))
				o->fs = 0, *o->mount = 0;
			else if (!strcmp(iface, UD_DRIVE))
				o->drive = 0;
		}
	if (!o->block && !o->fs && !o->drive)
		obj_drop(o);
	notify();
	return 0;
}

static int on_props(sd_bus_message *m, void *u, sd_bus_error *e)
{
	(void)u, (void)e;
	const char *iface = NULL, *path = sd_bus_message_get_path(m);
	Obj *o = path ? obj_of(path, 0) : NULL;
	if (!o || sd_bus_message_read(m, "s", &iface) < 0)
		return 0;
	if (!strcmp(iface, UD_BLOCK) || !strcmp(iface, UD_FS) || !strcmp(iface, UD_DRIVE)) {
		read_props(m, o, iface);
		notify();
	}
	return 0;
}

int disks_init(void (*on_changed)(void))
{
	changed_cb = on_changed;
	mtp_init(notify);
	sd_bus *b = bus_system();
	sd_bus_message *reply = NULL;
	if (b && sd_bus_call_method(b, UD, "/org/freedesktop/UDisks2", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects",
	                            NULL, &reply, "") >= 0) {
		if (sd_bus_message_enter_container(reply, 'a', "{oa{sa{sv}}}") > 0)
			while (sd_bus_message_enter_container(reply, 'e', "oa{sa{sv}}") > 0) {
				const char *path = NULL;
				if (sd_bus_message_read(reply, "o", &path) < 0)
					break;
				Obj *o = obj_of(path, 1);
				if (!o || read_ifaces(reply, o) < 0)
					break;
				if (!o->block && !o->fs && !o->drive)
					obj_drop(o);
				sd_bus_message_exit_container(reply);
			}
		sd_bus_message_unref(reply);
		sd_bus_match_signal(b, &slots[0], UD, "/org/freedesktop/UDisks2", "org.freedesktop.DBus.ObjectManager",
		                    "InterfacesAdded", on_added, NULL);
		sd_bus_match_signal(b, &slots[1], UD, "/org/freedesktop/UDisks2", "org.freedesktop.DBus.ObjectManager",
		                    "InterfacesRemoved", on_removed, NULL);
		sd_bus_match_signal(b, &slots[2], UD, NULL, "org.freedesktop.DBus.Properties", "PropertiesChanged", on_props, NULL);
		udisks_ok = 1;
	}
	if (b)
		bus_kick();
	rebuild();
	return ready ? 0 : -1;
}

void disks_refresh(void)
{
	mtp_refresh();
	rebuild();
}

int disks_ready(void)
{
	return ready;
}

int disks_list(const Volume **out)
{
	*out = vols;
	return nvols;
}

int disks_space(const Volume *v, unsigned long long *total, unsigned long long *free_)
{
	struct statvfs vs;
	if (!*v->mount)
		return -1;
	if (statvfs(v->mount, &vs) == 0 && (!v->mtp || vs.f_blocks > 0)) {
		*total = (unsigned long long)vs.f_blocks * vs.f_frsize;
		*free_ = (unsigned long long)vs.f_bavail * vs.f_frsize;
		return 0;
	}
	if (!v->mtp)
		return -1;
	/* (MTP mounts often put each storage — "Internal shared storage", "SD card" — in a folder of its own,
	 * with 0 blocks on the root; add up those top-level folders when they report their space) */
	DIR *d = opendir(v->mount);
	if (!d)
		return -1;
	unsigned long long tot = 0, fr = 0;
	int got = 0;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (de->d_name[0] == '.' && (!de->d_name[1] || (de->d_name[1] == '.' && !de->d_name[2])))
			continue;
		char sub[PATH_MAX];
		int k = snprintf(sub, sizeof sub, "%s/%s", v->mount, de->d_name);
		if (k > 0 && (size_t)k < sizeof sub && statvfs(sub, &vs) == 0 && vs.f_blocks > 0) {
			tot += (unsigned long long)vs.f_blocks * vs.f_frsize;
			fr += (unsigned long long)vs.f_bavail * vs.f_frsize;
			got = 1;
		}
	}
	closedir(d);
	if (!got)
		return -1;
	*total = tot;
	*free_ = fr;
	return 0;
}

/* ---------- doing things (asynchronously: polkit may ask for a password meanwhile) ---------- */

typedef struct {
	char obj[256], drive[256];
	int what;                  /* DISK_MOUNT, DISK_UNMOUNT, DISK_EJECT, DISK_POWEROFF */
	char pending[8][256];      /* (ejecting: the file systems on the drive, unmounted first) */
	int npending;
	DiskDone done;
	void *arg;
} Op;

static int step(Op *op);

static void finish(Op *op, int ok, const char *text)
{
	if (op->done)
		op->done(ok, text, op->arg);
	free(op);
	notify();
}

static int replied(sd_bus_message *m, void *userdata, sd_bus_error *e)
{
	(void)e;
	Op *op = userdata;
	const sd_bus_error *err = sd_bus_message_get_error(m);
	/* (an error; but one of an eject's unmounts finding it unmounted already is fine) */
	int ejecting = op->what == DISK_EJECT || op->what == DISK_POWEROFF;
	if (err && !(ejecting && op->npending >= 0 && err->name && !strcmp(err->name, UD ".Error.NotMounted"))) {
		finish(op, 0, err->message ? err->message : err->name);
		return 0;
	}
	if (op->what == DISK_MOUNT) {
		const char *where = NULL;
		sd_bus_message_read(m, "s", &where);
		finish(op, 1, where ? where : "");
		return 0;
	}
	if (op->what == DISK_UNMOUNT) {
		finish(op, 1, "");
		return 0;
	}
	if (op->npending < 0) {   /* (the eject or power-off itself answered) */
		finish(op, 1, "");
		return 0;
	}
	if (step(op) < 0)
		finish(op, 0, _("The disk couldn't be reached."));
	return 0;
}

static int call(Op *op, const char *path, const char *iface, const char *method)
{
	sd_bus *b = bus_system();
	sd_bus_message *m = NULL;
	int r = b ? sd_bus_message_new_method_call(b, &m, UD, path, iface, method) : -1;
	if (r >= 0)
		r = sd_bus_message_append(m, "a{sv}", 0);
	if (r >= 0)   /* (two minutes: time to type a password) */
		r = sd_bus_call_async(b, NULL, m, replied, op, 120 * 1000000ull);
	sd_bus_message_unref(m);
	bus_kick();
	return r < 0 ? -1 : 0;
}

/* ejecting: the next file system unmounted, then the drive ejected (or powered off) */
static int step(Op *op)
{
	if (op->npending > 0) {
		op->npending--;
		return call(op, op->pending[op->npending], UD_FS, "Unmount");
	}
	op->npending = -1;
	return call(op, op->drive, UD_DRIVE, op->what == DISK_EJECT ? "Eject" : "PowerOff");
}

int disks_do(const Volume *v, int what, DiskDone done, void *arg)
{
	if (!v)
		return -1;
	if (v->mtp || mtp_is_obj(v->obj))
		return mtp_do(v, what, done, arg);
	Op *op = calloc(1, sizeof *op);
	if (!op)
		return -1;
	snprintf(op->obj, sizeof op->obj, "%s", v->obj);
	snprintf(op->drive, sizeof op->drive, "%s", v->drive);
	op->what = what;
	op->done = done;
	op->arg = arg;
	int r;
	if (what == DISK_MOUNT || what == DISK_UNMOUNT)
		r = call(op, op->obj, UD_FS, what == DISK_MOUNT ? "Mount" : "Unmount");
	else {
		if (!*op->drive) {
			free(op);
			return -1;
		}
		for (int i = 0; i < nobjs && op->npending < 8; i++)   /* (what's mounted from this drive, all of it) */
			if (objs[i]->fs && *objs[i]->mount && !strcmp(objs[i]->drive_path, op->drive))
				snprintf(op->pending[op->npending++], sizeof op->pending[0], "%s", objs[i]->path);
		r = step(op);
	}
	if (r < 0)
		free(op);
	return r;
}

/* the volume mounted at (or holding) path: the one with the longest mount point that's a prefix of it */
const Volume *disks_for_path(const char *path)
{
	const Volume *best = NULL;
	size_t bl = 0;
	for (int i = 0; i < nvols; i++) {
		size_t l = strlen(vols[i].mount);
		if (l && l >= bl && !strncmp(path, vols[i].mount, l) && (path[l] == '/' || !path[l] || l == 1))
			best = &vols[i], bl = l;
	}
	return best;
}
