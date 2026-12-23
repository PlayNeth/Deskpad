/* The themes installed: GTK themes, icon themes and pointer themes, from the usual places (~/.themes,
 * ~/.icons, $XDG_DATA_HOME, $XDG_DATA_DIRS); for Display > Appearance and Mouse > Pointers. And libadwaita's
 * colours, which Appearance can set too. */
#define _GNU_SOURCE
#include "cpl.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <errno.h>
#include <unistd.h>

static int has_theme(const Theme *list, int n, const char *name)
{
	for (int i = 0; i < n; i++)
		if (!strcmp(list[i].name, name))
			return 1;
	return 0;
}

static int by_name(const void *a, const void *b)
{
	return i18n_collate(((const Theme *)a)->name, ((const Theme *)b)->name);
}

/* GTK themes: gtk-3.0/gtk.css; icon themes: an index.theme naming directories; pointers: a cursors/ folder */
static void scan_dir(const char *dir, int kind, Theme *list, int *n, int max)
{
	DIR *d = opendir(dir);
	struct dirent *de;
	while (d && (de = readdir(d)) && *n < max) {
		if (de->d_name[0] == '.' || strlen(de->d_name) >= sizeof list[0].name || has_theme(list, *n, de->d_name))
			continue;
		char p[1200];
		struct stat st;
		int ok = 0;
		if (kind == THEME_GTK) {
			snprintf(p, sizeof p, "%.1000s/%s/gtk-3.0/gtk.css", dir, de->d_name);
			ok = stat(p, &st) == 0;
		} else if (kind == THEME_CURSORS) {
			snprintf(p, sizeof p, "%.1000s/%s/cursors", dir, de->d_name);
			ok = stat(p, &st) == 0 && S_ISDIR(st.st_mode);
		} else {
			snprintf(p, sizeof p, "%.1000s/%s/index.theme", dir, de->d_name);
			FILE *f = fopen(p, "r");
			char line[256];
			while (f && fgets(line, sizeof line, f) && !ok)
				ok = !strncmp(line, "Directories=", 12) && line[12] > ' ';
			if (f)
				fclose(f);
			ok &= strcmp(de->d_name, "hicolor") != 0 && strcmp(de->d_name, "default") != 0;
		}
		if (ok)
			snprintf(list[(*n)++].name, sizeof list[0].name, "%s", de->d_name);
	}
	if (d)
		closedir(d);
}

/* the folders themes are in, in the order they're looked in: ~/.themes (~/.icons), $XDG_DATA_HOME's, then
   $XDG_DATA_DIRS'; how many */
static int theme_dirs(int kind, char out[][1100], int max)
{
	const char *home = getenv("HOME"), *dh = getenv("XDG_DATA_HOME"), *dd = getenv("XDG_DATA_DIRS");
	const char *sub = kind == THEME_GTK ? "themes" : "icons";
	int n = 0;
	snprintf(out[n++], 1100, "%s/.%s", home ? home : "", sub);
	if (dh && *dh)
		snprintf(out[n++], 1100, "%s/%s", dh, sub);
	else
		snprintf(out[n++], 1100, "%s/.local/share/%s", home ? home : "", sub);
	char dirs[2048];
	snprintf(dirs, sizeof dirs, "%s", dd && *dd ? dd : "/usr/local/share:/usr/share");
	for (char *save = NULL, *t = strtok_r(dirs, ":", &save); t && n < max; t = strtok_r(NULL, ":", &save))
		snprintf(out[n++], 1100, "%.1000s/%s", t, sub);
	return n;
}

int themes_scan(int kind, Theme *list, int max)
{
	char dirs[16][1100];
	int n = 0, nd = theme_dirs(kind, dirs, 16);
	for (int i = 0; i < nd; i++)
		scan_dir(dirs[i], kind, list, &n, max);
	qsort(list, (size_t)n, sizeof *list, by_name);
	return n;
}

/* takes a theme out of a list (one that's offered some other way); whether it was there */
int themes_drop(Theme *list, int *n, const char *name)
{
	for (int i = 0; i < *n; i++)
		if (!strcmp(list[i].name, name)) {
			memmove(&list[i], &list[i + 1], (size_t)(--*n - i) * sizeof *list);
			return 1;
		}
	return 0;
}

/* where a theme is: the first folder that has it, as the toolkits look; 0 when none has */
int themes_find(int kind, const char *name, char *out, size_t n)
{
	char dirs[16][1100];
	int nd = theme_dirs(kind, dirs, 16);
	for (int i = 0; i < nd; i++) {
		struct stat st;
		snprintf(out, n, "%.1000s/%.100s", dirs[i], name);
		if (stat(out, &st) == 0 && S_ISDIR(st.st_mode))
			return 1;
	}
	return 0;
}

/* the GTKs a theme has a version for (THEME_GTK2 | THEME_GTK3 | THEME_GTK4); GTK 3's own built in */
int themes_gtk_kits(const char *name)
{
	char dir[1200], p[1300];
	int kits = 0;
	if (themes_find(THEME_GTK, name, dir, sizeof dir)) {
		static const char *const files[3] = {"gtk-2.0/gtkrc", "gtk-3.0/gtk.css", "gtk-4.0/gtk.css"};
		for (int i = 0; i < 3; i++) {
			snprintf(p, sizeof p, "%s/%s", dir, files[i]);
			if (access(p, R_OK) == 0)
				kits |= 1 << i;
		}
	}
	static const char *const builtin[] = {"Adwaita", "Adwaita-dark", "HighContrast", "HighContrastInverse"};
	for (size_t i = 0; i < sizeof builtin / sizeof *builtin; i++)
		if (!strcmp(name, builtin[i]))
			kits |= THEME_GTK3;
	return kits;
}

void themes_fill(Widget *c, Theme *list, int *n, const char *current)
{
	if (*current && !has_theme(list, *n, current) && *n < MAX_THEMES)
		snprintf(list[(*n)++].name, sizeof list[0].name, "%s", current);
	const char *names[MAX_THEMES + 1];
	names[0] = _("(as set in GTK's settings)");
	for (int i = 0; i < *n; i++)
		names[i + 1] = list[i].name;
	ui_set_items(c, names, *n + 1);
	c->value = 0;
	for (int i = 0; i < *n; i++)
		if (!strcmp(list[i].name, current))
			c->value = i + 1;
}

/* ---------- libadwaita's colours ---------- */

/* deskpad-gtk's gtk-4.0/libadwaita.css, the first found */
static int adwaita_css(char *out, size_t n)
{
	char dirs[16][1100];
	int nd = theme_dirs(THEME_GTK, dirs, 16);
	for (int i = 0; i < nd; i++) {
		snprintf(out, n, "%.1000s/deskpad-gtk/gtk-4.0/libadwaita.css", dirs[i]);
		if (access(out, R_OK) == 0)
			return 1;
	}
	return 0;
}

static void user_css(char *out, size_t n)
{
	config_user_file(out, n, "gtk-4.0/gtk.css");
}

int adwaita_colours_available(void)
{
	char p[1200];
	return adwaita_css(p, sizeof p);
}

int adwaita_colours_on(void)
{
	char p[1100];
	user_css(p, sizeof p);
	char *s = config_read_text(p, 16u << 20);
	int on = s && strstr(s, ADW_BEGIN);
	free(s);
	return on;
}

int adwaita_colours_set(int on)
{
	char path[1100], css[1200];
	user_css(path, sizeof path);
	if (on && !adwaita_css(css, sizeof css))
		return -1;
	char *old = config_read_text(path, 16u << 20), *b = old ? strstr(old, ADW_BEGIN) : NULL, *e = b ? strstr(b, ADW_END) : NULL;
	if (!on && !b) {
		free(old);
		return 0;
	}
	char *s = NULL;
	size_t len = 0;
	FILE *m = open_memstream(&s, &len);
	if (!m) {
		free(old);
		return -1;
	}
	if (old && b) {   /* (the rest kept: what's before the block, and after it) */
		fwrite(old, 1, (size_t)(b - old), m);
		if (e) {
			e += strlen(ADW_END);
			if (*e == '\n')
				e++;
			fputs(e, m);
		} else if ((e = strchr(b, '\n')))   /* (its end taken out by hand: only the first line is surely ours) */
			fputs(e + 1, m);
	} else if (old)
		fputs(old, m);
	fflush(m);
	if (on)
		fprintf(m, "%s%s\n@import url(\"file://%s\");\n%s\n", len && s[len - 1] != '\n' ? "\n" : "", ADW_BEGIN,
		        css, ADW_END);
	fclose(m);
	free(old);
	int r = 0;
	if (!len) {   /* (nothing left: no file) */
		if (unlink(path) < 0 && errno != ENOENT)
			r = -1;
	} else {
		char dir[1100], tmp[1200];
		snprintf(dir, sizeof dir, "%s", path);
		*strrchr(dir, '/') = 0;
		mkdir(dir, 0755);
		snprintf(tmp, sizeof tmp, "%s.tmp", path);
		FILE *f = fopen(tmp, "w");
		if (!f || fwrite(s, 1, len, f) != len) {
			if (f)
				fclose(f);
			unlink(tmp);
			r = -1;
		} else if (fclose(f) != 0 || rename(tmp, path) != 0) {
			unlink(tmp);
			r = -1;
		}
	}
	free(s);
	return r;
}
