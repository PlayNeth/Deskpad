/* The low disk space warning, as Windows': a balloon when one of the computer's own disks is running out of space, and
 * another when it's all but full; a click on it opens Disk Cleanup for that disk. Each is said once, until there's room
 * again, and not at each login either (disks.c has which disks, and when). Looked at every few minutes, in a thread: a
 * disk that doesn't answer holds up nothing but that. deskpad.conf [notifications] low_disk turns it off (Taskbar and
 * Start Menu > Customize...). */
#define _GNU_SOURCE
#include "disks.h"
#include "notify.h"
#include "config.h"
#include "i18n.h"
#include "sys.h"
#include "ui.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <unistd.h>

#define FIRST_MS 30000        /* (the desktop's own starting left alone) */
#define EVERY_MS (5 * 60000)

typedef struct {
	int n;
	Disk disk[DISKS_MAX];
	char name[DISKS_MAX][PATH_MAX + 300];
	unsigned long long total[DISKS_MAX], avail[DISKS_MAX];   /* (total 0: it didn't say) */
} Look;

static int done[2] = {-1, -1};   /* (a pipe: the thread hands over what it found) */
static int looking;
static DiskState state[DISKS_MAX];
static int nstate;
static char state_file[1024];
static Atom a_me;

static void *look(void *arg)
{
	Look *l = arg;
	FILE *f = fopen("/proc/self/mountinfo", "r");
	const char *root = getenv("DESKPAD_SYSFS");
	if (f) {
		l->n = disks_read(f, root ? root : "", l->disk, DISKS_MAX);
		fclose(f);
	}
	for (int i = 0; i < l->n; i++) {
		struct statvfs v;
		if (statvfs(l->disk[i].dir, &v) != 0)
			continue;
		l->total[i] = (unsigned long long)v.f_blocks * v.f_frsize;
		l->avail[i] = (unsigned long long)v.f_bavail * v.f_frsize;
		disk_name(l->disk[i].dev, l->disk[i].dir, l->name[i], sizeof l->name[i]);
	}
	if (write(done[1], &l, sizeof l) != sizeof l)
		free(l);
	return NULL;
}

static void clean_up(const char *dir)
{
	sys_spawn((char *const[]){"deskpad-cleanup", (char *)dir, NULL});
}

static const char *tag_of(const char *dir)   /* (one balloon for each disk) */
{
	static char tag[120];
	snprintf(tag, sizeof tag, "lowdisk:%.100s", dir);
	return tag;
}

static void say(const Look *l, int i, int level)
{
	char body[1024], size[64];
	i18n_size(size, sizeof size, l->avail[i]);
	int can = !strncmp(l->disk[i].dev, "/dev/", 5);   /* (Disk Cleanup knows disks by their devices) */
	int k = snprintf(body, sizeof body, level == DISK_CRITICAL ? _("There is almost no disk space left on %.200s.")
	                                                         : _("You are running out of disk space on %.200s."), l->name[i]);
	k += snprintf(body + k, sizeof body - (size_t)k, "\n%s %s", _("Free space:"), size);
	if (can)
		snprintf(body + k, sizeof body - (size_t)k, "\n%s", _("To free some by deleting files that are no longer needed, click here."));
	notify_send_open(_("Low Disk Space"), body, level == DISK_CRITICAL ? "dialog-warning" : "drive-harddisk", URGENCY_NORMAL,
	                 tag_of(l->disk[i].dir), can ? clean_up : NULL, l->disk[i].dir);
}

static DiskState *state_of(const char *dir)
{
	for (int i = 0; i < nstate; i++)
		if (!strcmp(state[i].dir, dir))
			return &state[i];
	int i = nstate;
	if (i < DISKS_MAX)
		nstate++;
	else   /* (full: in the place of one there's nothing to remember of) */
		for (i = 0; i < DISKS_MAX - 1 && state[i].said; i++)
			;
	memset(&state[i], 0, sizeof state[i]);
	snprintf(state[i].dir, sizeof state[i].dir, "%s", dir);
	return &state[i];
}

static void looked(void *arg)
{
	(void)arg;
	Look *l;
	if (read(done[0], &l, sizeof l) != sizeof l)
		return;
	looking = 0;
	int changed = 0;
	for (int i = 0; i < l->n; i++) {
		if (!l->total[i])
			continue;
		DiskState *s = state_of(l->disk[i].dir);
		int was = s->said, level = disk_step(s, l->total[i], l->avail[i], time(NULL));
		changed |= s->said != was;
		if (level)
			say(l, i, level);
		else if (was && !s->said)   /* (there's room again: nothing to click any more) */
			notify_withdraw(tag_of(s->dir));
	}
	if (changed)
		disks_save(state_file, state, nstate);
	free(l);
}

static void check(void *arg)
{
	(void)arg;
	ui_timer_cancel(check, NULL);
	ui_timer(EVERY_MS, check, NULL);
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	int on = config_bool(c, "notifications", "low_disk", 1);
	config_free(c);
	if (!on || looking)   /* (one that hasn't come back: a disk that hangs; it's not asked again) */
		return;
	Look *l = calloc(1, sizeof *l);
	pthread_t t;
	if (l && pthread_create(&t, NULL, look, l) == 0) {
		pthread_detach(t);
		looking = 1;
	} else
		free(l);
}

void lowdisk_event(const XEvent *e)
{
	if (a_me && e->type == ClientMessage && e->xclient.message_type == a_me)   /* (the settings changed) */
		check(NULL);
}

void lowdisk_start(void)
{
	if (pipe2(done, O_CLOEXEC) != 0)
		return;
	a_me = XInternAtom(ui_display(), "_DESKPAD_NOTIFY", False);
	config_state_path(state_file, sizeof state_file, "lowdisk");
	nstate = disks_load(state_file, state, DISKS_MAX, time(NULL));
	ui_watch(done[0], looked, NULL);
	ui_timer(FIRST_MS, check, NULL);
}
