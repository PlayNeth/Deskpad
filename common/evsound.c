/* Event sounds: what each event plays, found in the sound theme, and played (see evsound.h). */
#define _GNU_SOURCE
#include "evsound.h"
#include "config.h"
#include "i18n.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

const SoundEvent sound_events[] = {
    {"login", N_("Start Deskpad"), "desktop-login|service-login"},
    {"logout", N_("Log Off"), "desktop-logout|service-logout"},
    {"shutdown", N_("Exit Deskpad"), "system-shutdown|desktop-logout|service-logout"},
    {"beep", N_("Default Beep"), "bell|dialog-information"},
    {"asterisk", N_("Asterisk"), "dialog-information"},
    {"exclamation", N_("Exclamation"), "dialog-warning|dialog-information"},
    {"critical", N_("Critical Stop"), "dialog-error"},
    {"question", N_("Question"), "dialog-question|window-question"},
    {"notification", N_("Notification"), "message-new-instant"},
    {"volume", N_("Volume Change"), "bell|dialog-information"},
    {"battery_low", N_("Low Battery Alarm"), "battery-low|dialog-warning"},
    {"battery_critical", N_("Critical Battery Alarm"), "battery-caution|suspend-error"},
    {"device_connect", N_("Device Connect"), "device-added"},
    {"device_disconnect", N_("Device Disconnect"), "device-removed"},
    {"open", N_("Open program"), ""},
    {"close", N_("Close program"), ""},
    {"minimize", N_("Minimize"), ""},
    {"maximize", N_("Maximize"), ""},
    {"restore", N_("Restore Down"), ""},
    {"recycle", N_("Empty Trash"), "trash-empty"},
    {"navigate", N_("Start Navigation"), "window-new"},
};
const int nsound_events = (int)(sizeof sound_events / sizeof *sound_events);

/* where sound themes are: $XDG_DATA_HOME/sounds, then each of $XDG_DATA_DIRS'; Deskpad's own theme first in each,
   then freedesktop.org's (which most themes inherit) */
static int theme_dirs(char (*out)[512], int max)
{
	char bases[8][512];
	int n = 0, nb = config_data_dirs(bases, 8, "sounds");
	static const char *const themes[] = {"deskpad", "freedesktop"};
	for (int t = 0; t < 2; t++)
		for (int b = 0; b < nb && n < max; b++)
			snprintf(out[n++], sizeof *out, "%.480s/%s/stereo", bases[b], themes[t]);
	return n;
}

/* the time of day, for sounds that have one for each: startup, log off, shut down */
static const char *period(void)
{
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	return tm.tm_hour >= 5 && tm.tm_hour < 12 ? "morning" : tm.tm_hour >= 12 && tm.tm_hour < 18 ? "afternoon" : "night";
}

static const char *const periods[] = {"-morning", "-afternoon", "-night"};

/* one theme name: dialog-question, else dialog (the spec's fallback, a part less each time) */
static int find_one(const char *name, char *out, size_t n)
{
	static const char *const exts[] = {".oga", ".ogg", ".wav"};
	char dirs[16][512], nm[64];
	int nd = theme_dirs(dirs, 16);
	snprintf(nm, sizeof nm, "%s", name);
	for (;;) {
		for (int d = 0; d < nd; d++)
			for (int e = 0; e < 3; e++) {
				snprintf(out, n, "%s/%s%s", dirs[d], nm, exts[e]);
				if (access(out, R_OK) == 0)
					return 1;
			}
		char *dash = strrchr(nm, '-');
		if (!dash)
			break;
		*dash = 0;
	}
	*out = 0;
	return 0;
}

int sound_find(const char *name, char *out, size_t n)
{
	*out = 0;
	if (!name || !*name || !strcmp(name, "none"))
		return 0;
	if (strchr(name, '/')) {
		snprintf(out, n, "%s", name);
		return access(out, R_OK) == 0;
	}
	char alts[256];
	snprintf(alts, sizeof alts, "%s", name);
	/* (each alternative's sound for this time of day first, then its exact name, before any shortened one) */
	for (char *save = NULL, *a = strtok_r(alts, "|", &save); a; a = strtok_r(NULL, "|", &save)) {
		char timed[96];
		snprintf(timed, sizeof timed, "%.80s-%s", a, period());
		if (find_one(timed, out, n) && strstr(out, timed))
			return 1;
	}
	snprintf(alts, sizeof alts, "%s", name);
	for (char *save = NULL, *a = strtok_r(alts, "|", &save); a; a = strtok_r(NULL, "|", &save))
		if (find_one(a, out, n) && strstr(out, a))
			return 1;
	snprintf(alts, sizeof alts, "%s", name);
	for (char *save = NULL, *a = strtok_r(alts, "|", &save); a; a = strtok_r(NULL, "|", &save))
		if (find_one(a, out, n))
			return 1;
	return 0;
}

/* deskpad.conf, read again only when it changed (windows open and close often) */
static Config *conf(void)
{
	static Config *c;
	static struct timespec mt;
	static char path[1024];
	if (!*path)
		config_path(path, sizeof path, "deskpad.conf");
	struct stat st;
	int have = stat(path, &st) == 0;
	if (c && have && st.st_mtim.tv_sec == mt.tv_sec && st.st_mtim.tv_nsec == mt.tv_nsec)
		return c;
	if (c)
		config_free(c);
	c = config_load(path);
	mt = have ? st.st_mtim : (struct timespec){0, 0};
	return c;
}

void sound_event_value(const char *id, char *out, size_t n)
{
	const char *def = "";
	for (int i = 0; i < nsound_events; i++)
		if (!strcmp(sound_events[i].id, id))
			def = sound_events[i].def;
	const char *v = config_get(conf(), "sounds", id, NULL);
	snprintf(out, n, "%s", v ? (strcmp(v, "none") ? v : "") : def);
}

/* what gives way to what: a new sound stops the one that's playing, as Windows' did, unless that one says more than it does
   (a device taken out, a low battery: not a window opening or "it's done" over it, and not both at once) */
enum { PASSING = 1, TELLING, ENDING };

static int rank_of(const char *id)
{
	static const char *const telling[] = {"login", "exclamation", "critical", "battery_low", "battery_critical", "device_connect",
	                                      "device_disconnect", "recycle"};
	for (size_t i = 0; i < sizeof telling / sizeof *telling; i++)
		if (!strcmp(id, telling[i]))
			return TELLING;
	return !strcmp(id, "logout") || !strcmp(id, "shutdown") ? ENDING : PASSING;
}

/* one sound at a time in the whole session: who's playing is in $XDG_RUNTIME_DIR/deskpad-sound ("PID RANK"), which stays
   locked until this process has become the player (so its name can be trusted). 0: not now */
static int my_turn(int rank)
{
	const char *dir = getenv("XDG_RUNTIME_DIR");
	char p[1024], b[40] = "", name[32] = "", state = 0;
	if (!dir || !*dir)
		return 1;
	snprintf(p, sizeof p, "%.1000s/deskpad-sound", dir);
	int fd = open(p, O_RDWR | O_CREAT | O_CLOEXEC, 0600), pid = 0, its = 0;
	if (fd < 0 || flock(fd, LOCK_EX) < 0)
		return 1;
	if (read(fd, b, sizeof b - 1) > 0 && sscanf(b, "%d %d", &pid, &its) == 2 && pid > 1) {
		snprintf(p, sizeof p, "/proc/%d/stat", pid);
		FILE *f = fopen(p, "r");
		if (f) {
			if (fscanf(f, "%*d (%31[^)]) %c", name, &state) != 2 || state == 'Z')   /* (Z: done, and not cleared away yet) */
				*name = 0;
			fclose(f);
		}
		if (!strcmp(name, "paplay") || !strcmp(name, "pw-play") || !strcmp(name, "aplay")) {
			if (its > rank)
				return 0;
			kill(pid, SIGTERM);
		}
	}
	int n = snprintf(b, sizeof b, "%d %d\n", (int)getpid(), rank);
	if (ftruncate(fd, 0) == 0 && pwrite(fd, b, (size_t)n, 0) != n)
		return 1;
	return 1;
}

static void player(const char *path, int rank)   /* (this process becomes it) */
{
	setsid();
	if (!my_turn(rank))
		_exit(0);
	/* (as an event's, so it's no program playing: not in the volume's list of them) */
	execlp("paplay", "paplay", "--property=media.role=event", path, (char *)NULL);
	execlp("pw-play", "pw-play", "--media-role=Notification", path, (char *)NULL);
	execlp("aplay", "aplay", "-q", path, (char *)NULL);
	_exit(127);
}

static void play(const char *path, int rank)
{
	if (!path || !*path)
		return;
	pid_t p = fork();
	if (p == 0) {
		if (fork() == 0)   /* (not waited for: the grandchild, adopted) */
			player(path, rank);
		_exit(0);
	}
	if (p > 0)
		waitpid(p, NULL, 0);
}

void sound_play_file(const char *path)
{
	play(path, TELLING);
}

void sound_play_note(const char *path)
{
	play(path, PASSING);
}

void sound_event(const char *id)
{
	char v[512], file[1024];
	sound_event_value(id, v, sizeof v);
	if (sound_find(v, file, sizeof file))
		play(file, rank_of(id));
}

int sound_event_child(const char *id)
{
	char v[512], file[1024];
	sound_event_value(id, v, sizeof v);
	if (!sound_find(v, file, sizeof file))
		return 0;
	pid_t p = fork();
	if (p == 0) {
		signal(SIGCHLD, SIG_DFL);
		player(file, ENDING);
	}
	return p > 0 ? p : 0;
}

static int by_name(const void *a, const void *b)
{
	return strcmp((const char *)a, (const char *)b);
}

int sound_theme_names(char (*out)[64], int max)
{
	char dirs[16][512];
	int nd = theme_dirs(dirs, 16), n = 0;
	for (int d = 0; d < nd; d++) {
		DIR *dir = opendir(dirs[d]);
		struct dirent *de;
		while (dir && (de = readdir(dir)) && n < max) {
			char *dot = strrchr(de->d_name, '.');
			if (de->d_name[0] == '.' || !dot || (strcmp(dot, ".oga") && strcmp(dot, ".ogg") && strcmp(dot, ".wav")) ||
			    dot - de->d_name >= 64)
				continue;
			char nm[64];
			snprintf(nm, sizeof nm, "%.*s", (int)(dot - de->d_name), de->d_name);
			for (int k = 0; k < 2 && n < max; k++) {   /* (one for each time of day: the name without it too) */
				int dup = 0;
				for (int i = 0; i < n && !dup; i++)
					dup = !strcmp(out[i], nm);
				if (!dup)
					snprintf(out[n++], 64, "%s", nm);
				char *dash = strrchr(nm, '-');
				int timed = 0;
				for (int p = 0; dash && p < 3; p++)
					timed |= !strcmp(dash, periods[p]);
				if (!timed)
					break;
				*dash = 0;
			}
		}
		if (dir)
			closedir(dir);
	}
	qsort(out, (size_t)n, sizeof *out, by_name);
	return n;
}
