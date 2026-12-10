/* The programs started with the session (XDG autostart): see autostart.h. */
#define _GNU_SOURCE
#include "autostart.h"
#include "config.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define DESKTOP_NAME "Deskpad"

static char *trim(char *s)
{
	while (isspace((unsigned char)*s))
		s++;
	size_t n = strlen(s);
	while (n && isspace((unsigned char)s[n - 1]))
		s[--n] = 0;
	return s;
}

static void user_dir(char *out, size_t n)
{
	config_user_file(out, n, "autostart");
}

/* the folders, most important first: yours, then $XDG_CONFIG_DIRS' (/etc/xdg) */
static int dirs(char out[][1024], int max)
{
	int n = 0;
	user_dir(out[n++], 1024);
	const char *cd = getenv("XDG_CONFIG_DIRS");
	char list[2048];
	snprintf(list, sizeof list, "%s", cd && *cd ? cd : "/etc/xdg");
	for (char *save, *d = strtok_r(list, ":", &save); d && n < max; d = strtok_r(NULL, ":", &save))
		if (*d == '/')
			snprintf(out[n++], 1024, "%s/autostart", d);
	return n;
}

static int listed_in(const char *list, const char *name)   /* ("GNOME;KDE;": is name there) */
{
	char tmp[512];
	snprintf(tmp, sizeof tmp, "%s", list);
	for (char *save, *t = strtok_r(tmp, ";", &save); t; t = strtok_r(NULL, ";", &save))
		if (!strcasecmp(trim(t), name))
			return 1;
	return 0;
}

static void read_file(const char *path, Autostart *a)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return;
	char line[2048], only[512] = "", not_in[512] = "", tryexec[512] = "", lang[16] = "", want[64];
	const char *l = getenv("LC_MESSAGES");
	if (!l || !*l)
		l = getenv("LANG");
	if (l)
		snprintf(lang, sizeof lang, "%.*s", (int)strcspn(l, ".@"), l);
	int in = 0, hidden = 0, gnome_off = 0, have_local = 0;
	while (fgets(line, sizeof line, f)) {
		char *s = trim(line);
		if (*s == '[') {
			in = !strcmp(s, "[Desktop Entry]");
			continue;
		}
		char *eq = strchr(s, '=');
		if (!in || !eq || *s == '#')
			continue;
		*eq = 0;
		char *k = trim(s), *v = trim(eq + 1);
		if (!strcmp(k, "Name") && !have_local)
			snprintf(a->name, sizeof a->name, "%s", v);
		else if (*lang && (snprintf(want, sizeof want, "Name[%s]", lang), !strcmp(k, want))) {
			snprintf(a->name, sizeof a->name, "%s", v);
			have_local = 1;
		} else if (!strcmp(k, "Comment"))
			snprintf(a->comment, sizeof a->comment, "%s", v);
		else if (!strcmp(k, "Exec"))
			snprintf(a->exec, sizeof a->exec, "%s", v);
		else if (!strcmp(k, "Icon"))
			snprintf(a->icon, sizeof a->icon, "%s", v);
		else if (!strcmp(k, "Hidden"))
			hidden = !strcmp(v, "true");
		else if (!strcmp(k, "X-GNOME-Autostart-enabled"))
			gnome_off = !strcmp(v, "false");
		else if (!strcmp(k, "OnlyShowIn"))
			snprintf(only, sizeof only, "%s", v);
		else if (!strcmp(k, "NotShowIn"))
			snprintf(not_in, sizeof not_in, "%s", v);
		else if (!strcmp(k, "TryExec"))
			snprintf(tryexec, sizeof tryexec, "%s", v);
	}
	fclose(f);
	a->enabled = !hidden && !gnome_off;
	/* (for another desktop only, or not for this one: not ours to start; KDE's, GNOME's own parts) */
	a->other_desktop = (*only && !listed_in(only, DESKTOP_NAME)) || listed_in(not_in, DESKTOP_NAME);
	char prog[512];
	snprintf(prog, sizeof prog, "%.*s", (int)strcspn(a->exec, " \t"), a->exec);
	a->missing = (*tryexec && !config_in_path(tryexec)) || !*prog || !config_in_path(prog);
	if (!*a->name)
		snprintf(a->name, sizeof a->name, "%.*s", (int)(strlen(a->id) > 8 ? strlen(a->id) - 8 : strlen(a->id)), a->id);
}

static int by_name(const void *x, const void *y)
{
	return strcasecmp(((const Autostart *)x)->name, ((const Autostart *)y)->name);
}

int autostart_list(Autostart *out, int max)
{
	char d[8][1024];
	int nd = dirs(d, 8), n = 0;
	for (int i = 0; i < nd; i++) {
		DIR *dir = opendir(d[i]);
		struct dirent *de;
		while (dir && (de = readdir(dir)) && n < max) {
			size_t l = strlen(de->d_name);
			if (l < 9 || strcmp(de->d_name + l - 8, ".desktop") || l >= sizeof out[0].id)
				continue;
			int seen = 0;   /* (the same id in your folder wins: it's your copy, or your change to it) */
			for (int k = 0; k < n && !seen; k++)
				seen = !strcmp(out[k].id, de->d_name);
			if (seen)
				continue;
			Autostart *a = &out[n];
			memset(a, 0, sizeof *a);
			snprintf(a->id, sizeof a->id, "%s", de->d_name);
			snprintf(a->path, sizeof a->path, "%.1000s/%.255s", d[i], de->d_name);
			a->user = i == 0;
			read_file(a->path, a);
			n++;
		}
		if (dir)
			closedir(dir);
	}
	for (int k = 0; k < n; k++)   /* (yours: is there a system one it changes?) */
		if (out[k].user)
			for (int i = 1; i < nd && !out[k].overrides; i++) {
				char p[1300];
				struct stat st;
				snprintf(p, sizeof p, "%s/%s", d[i], out[k].id);
				out[k].overrides = stat(p, &st) == 0;
			}
	qsort(out, (size_t)n, sizeof *out, by_name);
	return n;
}

/* Exec without its field codes (nothing is opened), for sh */
static void command(const char *exec, char *out, size_t n)
{
	size_t o = 0;
	for (const char *p = exec; *p && o + 1 < n; p++) {
		if (*p == '%' && p[1]) {
			p++;
			if (*p == '%')
				out[o++] = '%';
			continue;
		}
		out[o++] = *p;
	}
	out[o] = 0;
}

int autostart_run(void (*spawn)(const char *cmd))
{
	Autostart *list = calloc(128, sizeof *list);
	if (!list)
		return 0;
	int n = autostart_list(list, 128), started = 0;
	for (int i = 0; i < n; i++) {
		Autostart *a = &list[i];
		if (!a->enabled || a->other_desktop || a->missing)
			continue;
		char cmd[2100], line[2200];
		command(a->exec, cmd, sizeof cmd);
		snprintf(line, sizeof line, "exec %s", cmd);
		spawn(line);
		started++;
	}
	free(list);
	return started;
}

/* a file's text without its on/off lines (Hidden=, X-GNOME-Autostart-enabled=) */
static const char *without_state(const char *path, char *out, size_t n)
{
	size_t o = 0;
	out[0] = 0;
	FILE *f = fopen(path, "r");
	char line[2048];
	while (f && fgets(line, sizeof line, f))
		if (strncmp(line, "Hidden=", 7) && strncmp(line, "X-GNOME-Autostart-enabled=", 26) && o < n)
			o += (size_t)snprintf(out + o, n - o, "%s", line);
	if (f)
		fclose(f);
	return out;
}

int autostart_set(const Autostart *a, int on)
{
	char dir[1024], path[1300];
	user_dir(dir, sizeof dir);
	snprintf(path, sizeof path, "%s/%s", dir, a->id);
	if (on && a->user && a->overrides) {   /* (your copy is the system's but for being off: gone, the system's starts again) */
		char d[8][1024], sys[1300], mine[8192], theirs[8192];
		int nd = dirs(d, 8);
		for (int i = 1; i < nd; i++) {
			snprintf(sys, sizeof sys, "%.1000s/%.255s", d[i], a->id);
			if (access(sys, R_OK) != 0)
				continue;
			if (!strcmp(without_state(path, mine, sizeof mine), without_state(sys, theirs, sizeof theirs)))
				return unlink(path) == 0 ? 0 : -1;
			break;
		}
	}
	/* your own copy, with Hidden= set: the line replaced, or added under [Desktop Entry] */
	char *text = NULL;
	size_t len = 0;
	FILE *src = fopen(a->path, "r");
	FILE *mem = open_memstream(&text, &len);
	if (!mem) {
		if (src)
			fclose(src);
		return -1;
	}
	char line[2048];
	int done = 0;
	if (!src)
		fprintf(mem, "[Desktop Entry]\n");
	while (src && fgets(line, sizeof line, src)) {
		if (!strncmp(line, "Hidden=", 7) || !strncmp(line, "X-GNOME-Autostart-enabled=", 26))
			continue;
		fputs(line, mem);
		if (!done && !strncmp(line, "[Desktop Entry]", 15)) {
			fprintf(mem, "Hidden=%s\n", on ? "false" : "true");
			done = 1;
		}
	}
	if (!done)
		fprintf(mem, "Hidden=%s\n", on ? "false" : "true");
	if (src)
		fclose(src);
	fclose(mem);
	mkdir(dir, 0755);
	char tmp[1400];
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	FILE *out = fopen(tmp, "w");
	int ok = out && fwrite(text, 1, len, out) == len;
	if (out)
		ok = fclose(out) == 0 && ok;
	free(text);
	if (!ok || rename(tmp, path) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}
