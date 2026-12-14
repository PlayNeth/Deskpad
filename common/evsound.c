/* Event sounds: what each event plays, found in the sound theme, and played (see evsound.h). */
#define _GNU_SOURCE
#include "evsound.h"
#include "config.h"
#include "i18n.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
	char bases[8][400];
	int nb = 0, n = 0;
	const char *dh = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
	if (dh && *dh)
		snprintf(bases[nb++], sizeof *bases, "%s", dh);
	else if (home)
		snprintf(bases[nb++], sizeof *bases, "%s/.local/share", home);
	const char *dd = getenv("XDG_DATA_DIRS");
	char dirs[1024];
	snprintf(dirs, sizeof dirs, "%s", dd && *dd ? dd : "/usr/local/share:/usr/share");
	for (char *save = NULL, *d = strtok_r(dirs, ":", &save); d && nb < 8; d = strtok_r(NULL, ":", &save))
		snprintf(bases[nb++], sizeof *bases, "%.399s", d);
	static const char *const themes[] = {"deskpad", "freedesktop"};
	for (int t = 0; t < 2; t++)
		for (int b = 0; b < nb && n < max; b++)
			snprintf(out[n++], sizeof *out, "%.399s/sounds/%s/stereo", bases[b], themes[t]);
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

void sound_play_file(const char *path)
{
	if (!path || !*path)
		return;
	pid_t p = fork();
	if (p == 0) {
		if (fork() == 0) {   /* (not waited for: the grandchild, adopted) */
			setsid();
			execlp("paplay", "paplay", path, (char *)NULL);
			execlp("pw-play", "pw-play", path, (char *)NULL);
			execlp("aplay", "aplay", "-q", path, (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (p > 0)
		waitpid(p, NULL, 0);
}

void sound_event(const char *id)
{
	char v[512], file[1024];
	sound_event_value(id, v, sizeof v);
	if (sound_find(v, file, sizeof file))
		sound_play_file(file);
}

int sound_event_child(const char *id)
{
	char v[512], file[1024];
	sound_event_value(id, v, sizeof v);
	if (!sound_find(v, file, sizeof file))
		return 0;
	pid_t p = fork();
	if (p == 0) {
		setsid();
		signal(SIGCHLD, SIG_DFL);
		execlp("paplay", "paplay", file, (char *)NULL);
		execlp("pw-play", "pw-play", file, (char *)NULL);
		execlp("aplay", "aplay", "-q", file, (char *)NULL);
		_exit(127);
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
