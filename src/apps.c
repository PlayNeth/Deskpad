/* Programs: the installed applications, from their .desktop files (the XDG desktop entry spec),
 * in Windows-style folders by category. */
#include "deskpad.h"
#include "util.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

/* the folders, and which desktop categories go in each (the first match wins, so Settings before
 * System, and Games before everything) */
static const struct { const char *name, *cats; } folders[] = {
    {N_("Games"), "Game;"},
    {N_("Settings"), "Settings;"},
    {N_("Development"), "Development;"},
    {N_("Office"), "Office;"},
    {N_("Graphics"), "Graphics;"},
    {N_("Multimedia"), "AudioVideo;Audio;Video;"},
    {N_("Internet"), "Network;"},
    {N_("Education"), "Education;Science;"},
    {N_("System Tools"), "System;"},
    {N_("Accessories"), "Utility;"},
    {N_("Other"), NULL},
};
#define NFOLDERS (sizeof folders / sizeof *folders)

typedef struct {
	char *id, *name, *command, *icon;
	char *wmclass;   /* StartupWMClass: the window class its windows will have, when the file says */
	char *bin;       /* the program Exec runs (its file name), to recognise its windows by */
	char *file;      /* its .desktop file (Send To > Desktop copies it) */
	int folder;
} App;

static App *apps;
static int napps, capps;
static MenuItem *items;              /* every folder's apps, folder after folder */
static MenuItem programs[NFOLDERS];  /* the folders that have any */
static int nprograms;
static char **seen;                  /* desktop file ids already taken (the first in the search path wins) */
static int nseen, cseen;
static int scanned, dirty;            /* dirty: something changed in the folders since the last scan */
static unsigned generation;          /* bumped by every rescan (for whoever caches what apps_find said) */
static int watch_fd = -1;            /* inotify on every applications folder (and where a missing one would go) */
static long rescan_at = -1;          /* a change seen: rescan then (ms), once installs settle */

static char *xstrdup(const char *s)
{
	char *d = strdup(s ? s : "");
	if (!d) {
		perror("deskpad");
		exit(1);
	}
	return d;
}

static void *grow(void *p, int *cap, int need, size_t size)
{
	if (need <= *cap)
		return p;
	int c = *cap ? *cap * 2 : 64;
	while (c < need)
		c *= 2;
	void *q = realloc(p, (size_t)c * size);
	if (!q) {
		perror("deskpad");
		exit(1);
	}
	*cap = c;
	return q;
}

/* the directories, in order of precedence: the user's own first */
static int app_dirs(char dirs[][512], int max)
{
	int n = 0;
	const char *home = getenv("HOME"), *dh = getenv("XDG_DATA_HOME"), *dd = getenv("XDG_DATA_DIRS");
	if (dh && *dh)
		snprintf(dirs[n++], 512, "%s/applications", dh);
	else if (home)
		snprintf(dirs[n++], 512, "%s/.local/share/applications", home);
	char list[2048];
	snprintf(list, sizeof list, "%s", dd && *dd ? dd : "/usr/local/share:/usr/share");
	for (char *save = NULL, *d = strtok_r(list, ":", &save); d && n < max; d = strtok_r(NULL, ":", &save))
		if (*d)
			snprintf(dirs[n++], 512, "%s/applications", d);
	return n;
}

static int in_list(const char *list, const char *word)   /* "A;B;C;" contains word */
{
	size_t n = strlen(word);
	for (const char *p = list; p && *p;) {
		const char *end = strchr(p, ';');
		size_t len = end ? (size_t)(end - p) : strlen(p);
		if (len == n && !strncmp(p, word, n))
			return 1;
		p = end ? end + 1 : NULL;
	}
	return 0;
}

int in_path(const char *prog)
{
	if (strchr(prog, '/'))
		return access(prog, X_OK) == 0;
	const char *path = getenv("PATH");
	char buf[1024];
	for (const char *p = path ? path : "/usr/bin:/bin"; *p;) {
		const char *end = strchr(p, ':');
		size_t len = end ? (size_t)(end - p) : strlen(p);
		snprintf(buf, sizeof buf, "%.*s/%s", (int)len, p, prog);
		if (access(buf, X_OK) == 0)
			return 1;
		if (!end)
			break;
		p = end + 1;
	}
	return 0;
}

/* a value's escapes (\s \n \t \r \\) undone, in place */
static void unescape(char *s)
{
	char *o = s;
	for (; *s; s++) {
		if (*s == '\\' && s[1]) {
			s++;
			*o++ = *s == 's' ? ' ' : *s == 'n' ? '\n' : *s == 't' ? '\t' : *s == 'r' ? '\r' : *s;
		} else
			*o++ = *s;
	}
	*o = 0;
}

/* Exec= made runnable by sh: field codes dropped (nothing is opened with it from the menu),
 * Terminal= and Path= applied. Exec's own quoting is shell-compatible. */
static char *make_command(const char *exec, int terminal, const char *path)
{
	char cmd[4096];
	size_t o = 0;
	for (const char *p = exec; *p && o + 1 < sizeof cmd; p++) {
		if (*p == '%' && p[1]) {
			p++;
			if (*p == '%')
				cmd[o++] = '%';
			continue;   /* %f %F %u %U %i %c %k ... */
		}
		cmd[o++] = *p;
	}
	cmd[o] = 0;
	while (o > 0 && isspace((unsigned char)cmd[o - 1]))
		cmd[--o] = 0;
	char out[8192], q[2048];
	out[0] = 0;
	if (path && *path) {
		shell_quote(q, sizeof q, path);
		snprintf(out, sizeof out, "cd %s && ", q);
	}
	size_t l = strlen(out);
	if (terminal)
		snprintf(out + l, sizeof out - l, "%s -e %s", terminal_command(), cmd);
	else
		snprintf(out + l, sizeof out - l, "exec %s", cmd);
	return xstrdup(out);
}

static int seen_id(const char *id)
{
	for (int i = 0; i < nseen; i++)
		if (!strcmp(seen[i], id))
			return 1;
	seen = grow(seen, &cseen, nseen + 1, sizeof *seen);
	seen[nseen++] = xstrdup(id);
	return 0;
}

static void read_entry(const char *file, const char *id, const char *lang_full, const char *lang)
{
	if (seen_id(id))   /* the same id earlier in the path (the user's copy) wins, hidden or not */
		return;
	FILE *f = fopen(file, "r");
	if (!f)
		return;
	char name[256] = "", name_full[256] = "", name_lang[256] = "", exec[4096] = "", tryexec[1024] = "",
	     cats[1024] = "", only[512] = "", not[512] = "", path[1024] = "", type[64] = "", icon[512] = "",
	     wmclass[256] = "";
	int nodisplay = 0, hidden = 0, terminal = 0, in_entry = 0;
	char *buf = NULL;
	size_t cap = 0;
	ssize_t len;
	while ((len = getline(&buf, &cap, f)) > 0) {
		while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r'))
			buf[--len] = 0;
		if (buf[0] == '[') {
			in_entry = !strcmp(buf, "[Desktop Entry]");
			continue;
		}
		if (!in_entry || buf[0] == '#')
			continue;
		char *eq = strchr(buf, '=');
		if (!eq)
			continue;
		char *k = buf, *v = eq + 1, *ke = eq;
		while (ke > k && isspace((unsigned char)ke[-1]))
			ke--;
		*ke = 0;
		while (isspace((unsigned char)*v))
			v++;
		unescape(v);
#define TAKE(dst) snprintf(dst, sizeof dst, "%s", v)
		if (!strcmp(k, "Name"))
			TAKE(name);
		else if (!strncmp(k, "Name[", 5)) {
			size_t n = strlen(k + 5);
			if (n && k[5 + n - 1] == ']') {
				k[5 + n - 1] = 0;
				if (*lang_full && !strcmp(k + 5, lang_full))
					TAKE(name_full);
				else if (*lang && !strcmp(k + 5, lang))
					TAKE(name_lang);
			}
		} else if (!strcmp(k, "Exec"))
			TAKE(exec);
		else if (!strcmp(k, "TryExec"))
			TAKE(tryexec);
		else if (!strcmp(k, "Categories"))
			TAKE(cats);
		else if (!strcmp(k, "OnlyShowIn"))
			TAKE(only);
		else if (!strcmp(k, "NotShowIn"))
			TAKE(not);
		else if (!strcmp(k, "Path"))
			TAKE(path);
		else if (!strcmp(k, "Type"))
			TAKE(type);
		else if (!strcmp(k, "Icon"))
			TAKE(icon);
		else if (!strcmp(k, "StartupWMClass"))
			TAKE(wmclass);
		else if (!strcmp(k, "NoDisplay"))
			nodisplay = !strcmp(v, "true");
		else if (!strcmp(k, "Hidden"))
			hidden = !strcmp(v, "true");
		else if (!strcmp(k, "Terminal"))
			terminal = !strcmp(v, "true");
#undef TAKE
	}
	free(buf);
	fclose(f);
	if (strcmp(type, "Application") || nodisplay || hidden || !*exec || !*name)
		return;
	if ((*only && !in_list(only, "Deskpad")) || in_list(not, "Deskpad"))
		return;
	if (*tryexec && !in_path(tryexec))
		return;
	int folder = (int)NFOLDERS - 1;
	for (int i = 0; i < (int)NFOLDERS - 1; i++) {
		char c[64];
		for (const char *p = folders[i].cats; *p;) {
			const char *end = strchr(p, ';');
			snprintf(c, sizeof c, "%.*s", (int)(end - p), p);
			if (in_list(cats, c)) {
				folder = i;
				goto found;
			}
			p = end + 1;
		}
	}
found:;
	/* the program Exec runs: past "env" and VAR=value, unquoted, its file name only */
	char bin[256] = "";
	const char *p = exec;
	for (;;) {
		while (*p == ' ' || *p == '\t')
			p++;
		char tok[512];
		size_t n = 0;
		char quote = (*p == '"' || *p == '\'') ? *p++ : 0;
		while (*p && n + 1 < sizeof tok && (quote ? *p != quote : (*p != ' ' && *p != '\t')))
			tok[n++] = *p++;
		tok[n] = 0;
		if (quote && *p)
			p++;
		if (!n)
			break;
		if (!strcmp(tok, "env") || strchr(tok, '='))
			continue;
		const char *slash = strrchr(tok, '/');
		snprintf(bin, sizeof bin, "%.255s", slash ? slash + 1 : tok);
		break;
	}
	apps = grow(apps, &capps, napps + 1, sizeof *apps);
	apps[napps++] = (App){xstrdup(id), xstrdup(*name_full ? name_full : *name_lang ? name_lang : name),
	                      make_command(exec, terminal, path), xstrdup(icon), xstrdup(wmclass), xstrdup(bin), xstrdup(file), folder};
}

#define WATCH_MASK (IN_CREATE | IN_DELETE | IN_MODIFY | IN_CLOSE_WRITE | IN_MOVED_FROM | IN_MOVED_TO | IN_DELETE_SELF)

/* a directory and its subdirectories; the id of a/b/c.desktop is a-b-c.desktop */
static void scan_dir(const char *dir, const char *prefix, const char *lf, const char *l, int depth)
{
	DIR *d = opendir(dir);
	if (!d)
		return;
	if (watch_fd >= 0)   /* (adding a watch again is harmless: the same one comes back) */
		inotify_add_watch(watch_fd, dir, WATCH_MASK);
	struct dirent *e;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		char file[1024], id[512];
		snprintf(file, sizeof file, "%s/%s", dir, e->d_name);
		snprintf(id, sizeof id, "%s%s", prefix, e->d_name);
		struct stat st;
		if (stat(file, &st) != 0)
			continue;
		if (S_ISDIR(st.st_mode)) {
			if (depth < 4) {
				char sub[sizeof id + 1];
				snprintf(sub, sizeof sub, "%s-", id);
				scan_dir(file, sub, lf, l, depth + 1);
			}
		} else {
			size_t n = strlen(e->d_name);
			if (n > 8 && !strcmp(e->d_name + n - 8, ".desktop"))
				read_entry(file, id, lf, l);
		}
	}
	closedir(d);
}

static int by_name(const void *a, const void *b)
{
	const App *x = a, *y = b;
	if (x->folder != y->folder)
		return x->folder - y->folder;
	return i18n_collate(x->name, y->name);
}

static int folder_by_name(const void *a, const void *b)
{
	return i18n_collate(((const MenuItem *)a)->label, ((const MenuItem *)b)->label);
}

static void clear(void)
{
	for (int i = 0; i < napps; i++) {
		free(apps[i].id);
		free(apps[i].name);
		free(apps[i].command);
		free(apps[i].icon);
		free(apps[i].wmclass);
		free(apps[i].bin);
		free(apps[i].file);
	}
	napps = 0;
	for (int i = 0; i < nseen; i++)
		free(seen[i]);
	nseen = 0;
	free(items);
	items = NULL;
	nprograms = 0;
}

int apps_watch_fd(void);

static void rescan(void)
{
	apps_watch_fd();   /* (watching starts with the first scan) */
	clear();
	/* the language for Name[..]: pt_BR.UTF-8@x -> "pt_BR" and "pt" */
	const char *lc = getenv("LC_ALL");
	if (!lc || !*lc)
		lc = getenv("LC_MESSAGES");
	if (!lc || !*lc)
		lc = getenv("LANG");
	char lf[32] = "", l[16] = "";
	if (lc && *lc && strcmp(lc, "C") && strcmp(lc, "POSIX")) {
		snprintf(lf, sizeof lf, "%.*s", (int)strcspn(lc, ".@"), lc);
		snprintf(l, sizeof l, "%.*s", (int)strcspn(lf, "_"), lf);
	}
	char dirs[16][512];
	int nd = app_dirs(dirs, 16);
	for (int i = 0; i < nd; i++) {
		scan_dir(dirs[i], "", lf, l, 0);
		struct stat st;
		if (watch_fd >= 0 && stat(dirs[i], &st) != 0) {   /* (not there yet: watch where it would appear) */
			char parent[512];
			snprintf(parent, sizeof parent, "%.500s", dirs[i]);
			char *slash = strrchr(parent, '/');
			if (slash && slash != parent) {
				*slash = 0;
				inotify_add_watch(watch_fd, parent, IN_CREATE | IN_MOVED_TO);
			}
		}
	}
	generation++;
	if (!napps)
		return;
	qsort(apps, (size_t)napps, sizeof *apps, by_name);
	items = calloc((size_t)napps, sizeof *items);
	if (!items) {
		perror("deskpad");
		exit(1);
	}
	for (int i = 0; i < napps; i++) {
		items[i] = (MenuItem){.label = apps[i].name, .command = apps[i].command, .icon = MENU_ICON_APP,
		                      .icon_name = *apps[i].icon ? apps[i].icon : NULL, .data = apps[i].id};
		if (i == 0 || apps[i].folder != apps[i - 1].folder)
			programs[nprograms++] = (MenuItem){.label = _(folders[apps[i].folder].name), .sub = &items[i],
			                                   .icon = MENU_ICON_FOLDER};
		programs[nprograms - 1].nsub++;
	}
	qsort(programs, (size_t)nprograms, sizeof *programs, folder_by_name);
}

/* the id a program has now, for one it had before (what's pinned, and the programs used most, were kept under that) */
const char *apps_renamed(const char *id)
{
	static const char *const was[][2] = {{"deskpad-wordpad.desktop", "deskpad-write.desktop"}, {"deskpad-pdf.desktop", "deskpad-folio.desktop"}};
	for (size_t i = 0; i < sizeof was / sizeof *was; i++)
		if (!strcmp(id, was[i][0]))
			return was[i][1];
	return id;
}

int apps_find(const char *id, const char **name, const char **command, const char **icon)
{
	for (int i = 0; i < napps; i++)
		if (!strcmp(apps[i].id, id)) {
			*name = apps[i].name;
			*command = apps[i].command;
			*icon = *apps[i].icon ? apps[i].icon : NULL;
			return 1;
		}
	return 0;
}

const char *apps_bin(const char *id)
{
	for (int i = 0; i < napps; i++)
		if (!strcmp(apps[i].id, id))
			return apps[i].bin;
	return NULL;
}

const char *apps_file(const char *id)
{
	for (int i = 0; i < napps; i++)
		if (!strcmp(apps[i].id, id))
			return apps[i].file;
	return NULL;
}

const MenuItem *apps_programs(int *n)
{
	if (!scanned || dirty) {   /* (changes are noticed by inotify: nothing to check here) */
		scanned = 1;
		dirty = 0;
		rescan_at = -1;
		rescan();
	}
	*n = nprograms;
	return programs;
}

static int same(const char *a, const char *b)
{
	return a && b && *a && *b && !strcasecmp(a, b);
}

/* which program a window belongs to (its desktop file id), or NULL: what GTK names it, the class its
 * desktop file promises, the desktop file named like the class, then the program's file name */
const char *apps_match(const char *res_class, const char *res_name, const char *gtk_id, const char *exe)
{
	for (int pass = 0; pass < 4; pass++)
		for (int i = 0; i < napps; i++) {
			const App *a = &apps[i];
			char stem[256];
			snprintf(stem, sizeof stem, "%s", a->id);
			char *dot = strstr(stem, ".desktop");
			if (dot)
				*dot = 0;
			const char *last = strrchr(stem, '.');   /* (org.gnome.Nautilus: "Nautilus" too) */
			int hit = 0;
			switch (pass) {
			case 0:
				hit = same(stem, gtk_id);
				break;
			case 1:
				hit = same(a->wmclass, res_class) || same(a->wmclass, res_name);
				break;
			case 2:
				hit = same(stem, res_class) || same(stem, res_name) || (last && (same(last + 1, res_class) ||
				                                                                 same(last + 1, res_name)));
				break;
			case 3:
				hit = same(a->bin, res_name) || same(a->bin, exe);
				break;
			}
			if (hit)
				return a->id;
		}
	return NULL;
}

unsigned apps_generation(void)
{
	return generation;
}

int apps_watch_fd(void)
{
	if (watch_fd < 0)
		watch_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	return watch_fd;
}

/* inotify said something changed: rescan a little later (a package install writes many files) */
void apps_changed(void)
{
	char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	while (read(watch_fd, buf, sizeof buf) > 0)
		;
	dirty = 1;
	rescan_at = now_ms() + 700;
}

/* the delayed rescan; returns ms until it's due, or -1. `can` is 0 while a menu shows the old list */
int apps_tick(int can)
{
	if (rescan_at < 0)
		return -1;
	long left = rescan_at - now_ms();
	if (left > 0)
		return (int)left;
	if (!can)
		return 200;
	int n;
	apps_programs(&n);
	return -2;   /* (rescanned: the caller redraws what shows apps) */
}
