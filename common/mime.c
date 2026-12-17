/* The programs and the file types they open (see mime.h). The programs: every .desktop file of type
 * Application in the applications folders ($XDG_DATA_HOME, then $XDG_DATA_DIRS; the first one found of a
 * desktop id wins). The defaults: mimeapps.list's [Default Applications], read in the spec's order (the
 * user's own first, Deskpad's own before the general one); written only to ~/.config/mimeapps.list. */
#define _GNU_SOURCE
#include "mime.h"
#include "config.h"
#include "i18n.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAX_DIRS 16

static MimeApp **apps;
static int napps, loaded;

/* ---------- small helpers ---------- */

static char *trim(char *s)
{
	while (isspace((unsigned char)*s))
		s++;
	size_t n = strlen(s);
	while (n && isspace((unsigned char)s[n - 1]))
		s[--n] = 0;
	return s;
}

static const char *home(void)
{
	const char *h = getenv("HOME");
	return h ? h : "";
}

static void config_home(char *out, size_t n)
{
	config_user_file(out, n, "");
}

/* the data folders, most important first: $XDG_DATA_HOME, then $XDG_DATA_DIRS */
static int data_dirs(char dirs[][1024], int max)
{
	int n = 0;
	const char *dh = getenv("XDG_DATA_HOME");
	if (dh && *dh == '/')
		snprintf(dirs[n++], 1024, "%s", dh);
	else
		snprintf(dirs[n++], 1024, "%s/.local/share", home());
	const char *dd = getenv("XDG_DATA_DIRS");
	char list[4096];
	snprintf(list, sizeof list, "%s", dd && *dd ? dd : "/usr/local/share:/usr/share");
	char *save = NULL;
	for (char *d = strtok_r(list, ":", &save); d && n < max; d = strtok_r(NULL, ":", &save))
		if (*d == '/')
			snprintf(dirs[n++], 1024, "%s", d);
	return n;
}

/* the language's suffixes for a localized key: "pt_BR", "pt" (none for C) */
static void lang_codes(char *full, size_t fn, char *lang, size_t ln)
{
	const char *lc = getenv("LC_ALL");
	if (!lc || !*lc)
		lc = getenv("LC_MESSAGES");
	if (!lc || !*lc)
		lc = getenv("LANG");
	*full = *lang = 0;
	if (lc && *lc && strcmp(lc, "C") && strcmp(lc, "POSIX") && strncmp(lc, "C.", 2)) {
		snprintf(full, fn, "%.*s", (int)strcspn(lc, ".@"), lc);
		snprintf(lang, ln, "%.*s", (int)strcspn(full, "_"), full);
	}
}

/* ---------- the programs ---------- */

static void free_app(MimeApp *a)
{
	if (!a)
		return;
	free(a->id);
	free(a->name);
	free(a->exec);
	free(a->icon);
	free(a->categories);
	for (int i = 0; i < a->ntypes; i++)
		free(a->types[i]);
	free(a->types);
	free(a);
}

static int find_index(const char *id)
{
	for (int i = 0; i < napps; i++)
		if (!strcmp(apps[i]->id, id))
			return i;
	return -1;
}

/* one .desktop file: NULL when it isn't a program to offer (Hidden, not an Application, no Exec) */
static MimeApp *read_desktop(const char *path, const char *id)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return NULL;
	char full[32], lang[16], *line = NULL;
	size_t cap = 0;
	lang_codes(full, sizeof full, lang, sizeof lang);
	char name[512] = "", name_full[512] = "", name_lang[512] = "", exec[2048] = "", icon[256] = "", types[4096] = "",
	     cats[512] = "", type[64] = "";
	int in = 0, hidden = 0, nodisplay = 0, term = 0;
	while (getline(&line, &cap, f) >= 0) {   /* (a line whole, however long: a long Comment= can't make a key) */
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
		char want[64];
		if (!strcmp(k, "Name"))
			snprintf(name, sizeof name, "%s", v);
		else if (*full && (snprintf(want, sizeof want, "Name[%s]", full), !strcmp(k, want)))
			snprintf(name_full, sizeof name_full, "%s", v);
		else if (*lang && (snprintf(want, sizeof want, "Name[%s]", lang), !strcmp(k, want)))
			snprintf(name_lang, sizeof name_lang, "%s", v);
		else if (!strcmp(k, "Exec"))   /* (one too long to keep isn't cut short: there's none) */
			snprintf(exec, sizeof exec, "%s", strlen(v) < sizeof exec ? v : "");
		else if (!strcmp(k, "Icon"))
			snprintf(icon, sizeof icon, "%s", v);
		else if (!strcmp(k, "MimeType"))
			snprintf(types, sizeof types, "%s", v);
		else if (!strcmp(k, "Categories"))
			snprintf(cats, sizeof cats, "%s", v);
		else if (!strcmp(k, "Type"))
			snprintf(type, sizeof type, "%s", v);
		else if (!strcmp(k, "Hidden"))
			hidden = !strcmp(v, "true");
		else if (!strcmp(k, "NoDisplay"))
			nodisplay = !strcmp(v, "true");
		else if (!strcmp(k, "Terminal"))
			term = !strcmp(v, "true");
	}
	free(line);
	fclose(f);
	if (hidden || strcmp(type, "Application") || !*exec || !*name)
		return NULL;
	MimeApp *a = calloc(1, sizeof *a);
	if (!a)
		return NULL;
	a->id = strdup(id);
	a->name = strdup(*name_full ? name_full : *name_lang ? name_lang : name);
	a->exec = strdup(exec);
	a->icon = strdup(icon);
	a->categories = strdup(cats);
	a->hidden = nodisplay;
	a->terminal = term;
	if (!a->id || !a->name || !a->exec || !a->icon || !a->categories) {
		free_app(a);
		return NULL;
	}
	char *save = NULL;
	for (char *t = strtok_r(types, ";", &save); t; t = strtok_r(NULL, ";", &save)) {
		t = trim(t);
		if (!*t)
			continue;
		char **nt = realloc(a->types, (size_t)(a->ntypes + 1) * sizeof *nt);
		if (!nt)
			break;
		a->types = nt;
		if ((a->types[a->ntypes] = strdup(t)))
			a->ntypes++;
	}
	return a;
}

/* a folder of .desktop files, and its subfolders (their ids: "kde-dolphin.desktop" for kde/dolphin.desktop) */
static void scan(const char *dir, const char *prefix, int depth)
{
	DIR *d = opendir(dir);
	struct dirent *de;
	while (d && (de = readdir(d))) {
		if (de->d_name[0] == '.')
			continue;
		char path[2048], id[512];
		if (snprintf(path, sizeof path, "%s/%s", dir, de->d_name) >= (int)sizeof path)
			continue;
		struct stat st;
		if (stat(path, &st) != 0)
			continue;
		if (S_ISDIR(st.st_mode)) {
			if (depth < 3 && snprintf(id, sizeof id, "%s%s-", prefix, de->d_name) < (int)sizeof id)
				scan(path, id, depth + 1);
			continue;
		}
		size_t l = strlen(de->d_name);
		if (l < 9 || strcmp(de->d_name + l - 8, ".desktop") ||
		    snprintf(id, sizeof id, "%s%s", prefix, de->d_name) >= (int)sizeof id)
			continue;
		if (find_index(id) >= 0)   /* (an earlier folder's wins, even a hidden one: Hidden=true hides it) */
			continue;
		MimeApp *a = read_desktop(path, id);
		MimeApp **na = realloc(apps, (size_t)(napps + 1) * sizeof *na);
		if (!na) {
			free_app(a);
			break;
		}
		apps = na;
		if (a)
			apps[napps++] = a;
		else if ((a = calloc(1, sizeof *a)) && (a->id = strdup(id))) {   /* (a hidden one: remembered, so it hides the others) */
			a->name = strdup("");
			a->exec = NULL;
			apps[napps++] = a;
		} else
			free(a);
	}
	if (d)
		closedir(d);
}

static int by_name(const void *x, const void *y)
{
	const MimeApp *a = *(MimeApp *const *)x, *b = *(MimeApp *const *)y;
	return i18n_collate(a->name ? a->name : "", b->name ? b->name : "");
}

static void load(void)
{
	if (loaded)
		return;
	loaded = 1;
	char dirs[MAX_DIRS][1024];
	int nd = data_dirs(dirs, MAX_DIRS);
	for (int i = 0; i < nd; i++) {
		char p[1100];
		snprintf(p, sizeof p, "%.1000s/applications", dirs[i]);
		scan(p, "", 0);
	}
	int k = 0;   /* (the hidden ones only stood in the way of others of their name: gone now) */
	for (int i = 0; i < napps; i++) {
		if (apps[i]->exec)
			apps[k++] = apps[i];
		else
			free_app(apps[i]);
	}
	napps = k;
	if (napps)   /* (none at all: there's no list to hand qsort) */
		qsort(apps, (size_t)napps, sizeof *apps, by_name);
}

int mime_apps(const MimeApp *const **out)
{
	load();
	*out = (const MimeApp *const *)apps;
	return napps;
}

static char **all_types;
static int nall_types;

void mime_reload(void)
{
	for (int i = 0; i < napps; i++)
		free_app(apps[i]);
	free(apps);
	apps = NULL;
	napps = loaded = 0;
	for (int i = 0; i < nall_types; i++)
		free(all_types[i]);
	free(all_types);
	all_types = NULL;
	nall_types = 0;
}

const MimeApp *mime_app(const char *id)
{
	load();
	int i = id ? find_index(id) : -1;
	return i >= 0 ? apps[i] : NULL;
}

/* ---------- aliases: application/csv is text/csv (shared-mime-info's aliases file) ---------- */

static char **alias_from, **alias_to;
static int naliases, aliases_loaded;

static int cmp_alias(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

static void load_aliases(void)
{
	if (aliases_loaded)
		return;
	aliases_loaded = 1;
	FILE *f = fopen("/usr/share/mime/aliases", "r");
	char line[512];
	int cap = 0;
	char **pairs = NULL;   /* (alias, then its type: sorted by alias, as one array of pairs) */
	while (f && fgets(line, sizeof line, f)) {
		char a[256], t[256];
		if (sscanf(line, "%255s %255s", a, t) != 2)
			continue;
		if (naliases == cap) {
			cap = cap ? cap * 2 : 512;
			char **np = realloc(pairs, (size_t)cap * 2 * sizeof *np);
			if (!np)
				break;
			pairs = np;
		}
		pairs[naliases * 2] = strdup(a);
		pairs[naliases * 2 + 1] = strdup(t);
		if (pairs[naliases * 2] && pairs[naliases * 2 + 1])
			naliases++;
	}
	if (f)
		fclose(f);
	if (naliases)
		qsort(pairs, (size_t)naliases, 2 * sizeof *pairs, cmp_alias);
	alias_from = pairs;
	alias_to = pairs ? pairs + 1 : NULL;
}

/* the type itself, not an alias of it */
static const char *canonical(const char *type)
{
	load_aliases();
	int lo = 0, hi = naliases - 1;
	while (lo <= hi) {
		int mid = (lo + hi) / 2, c = strcmp(type, alias_from[mid * 2]);
		if (!c)
			return alias_to[mid * 2];
		if (c < 0)
			hi = mid - 1;
		else
			lo = mid + 1;
	}
	return type;
}

int mime_opens(const MimeApp *a, const char *type)
{
	const char *t = canonical(type);
	for (int i = 0; a && i < a->ntypes; i++)
		if (!strcmp(a->types[i], type) || !strcmp(canonical(a->types[i]), t))
			return 1;
	return 0;
}

/* ---------- mimeapps.list ---------- */

/* the files, in the order they count */
static int list_files(char files[][1100], int max)
{
	char ch[1024], dirs[MAX_DIRS][1024];
	int n = 0;
	config_home(ch, sizeof ch);
	snprintf(files[n++], 1100, "%.1000s/deskpad-mimeapps.list", ch);
	snprintf(files[n++], 1100, "%.1000s/mimeapps.list", ch);
	const char *cd = getenv("XDG_CONFIG_DIRS");
	char list[2048];
	snprintf(list, sizeof list, "%s", cd && *cd ? cd : "/etc/xdg");
	char *save = NULL;
	for (char *d = strtok_r(list, ":", &save); d && n + 2 <= max; d = strtok_r(NULL, ":", &save)) {
		snprintf(files[n++], 1100, "%.1000s/deskpad-mimeapps.list", d);
		snprintf(files[n++], 1100, "%.1000s/mimeapps.list", d);
	}
	int nd = data_dirs(dirs, MAX_DIRS);
	for (int i = 0; i < nd && n + 2 <= max; i++) {
		snprintf(files[n++], 1100, "%.1000s/applications/deskpad-mimeapps.list", dirs[i]);
		snprintf(files[n++], 1100, "%.1000s/applications/mimeapps.list", dirs[i]);
	}
	return n;
}

/* the first installed program a file's section lists for a type; NULL for none */
static const MimeApp *listed(const char *file, const char *section, const char *type)
{
	FILE *f = fopen(file, "r");
	if (!f)
		return NULL;
	char line[4096], head[128];
	snprintf(head, sizeof head, "[%s]", section);
	const MimeApp *found = NULL;
	int in = 0;
	size_t tl = strlen(type);
	while (!found && fgets(line, sizeof line, f)) {
		char *s = trim(line);
		if (*s == '[') {
			in = !strcmp(s, head);
			continue;
		}
		if (!in || strncmp(s, type, tl))
			continue;
		char *v = s + tl;
		while (*v == ' ')
			v++;
		if (*v != '=')
			continue;
		char *save = NULL;
		for (char *id = strtok_r(v + 1, ";", &save); id && !found; id = strtok_r(NULL, ";", &save))
			found = mime_app(trim(id));
	}
	fclose(f);
	return found;
}

static int removed(const char *type, const char *id)   /* (the user's own [Removed Associations]) */
{
	char ch[1024], file[1100];
	config_home(ch, sizeof ch);
	snprintf(file, sizeof file, "%s/mimeapps.list", ch);
	FILE *f = fopen(file, "r");
	if (!f)
		return 0;
	char line[4096];
	int in = 0, hit = 0;
	size_t tl = strlen(type);
	while (!hit && fgets(line, sizeof line, f)) {
		char *s = trim(line);
		if (*s == '[') {
			in = !strcmp(s, "[Removed Associations]");
			continue;
		}
		if (!in || strncmp(s, type, tl) || s[tl] != '=')
			continue;
		char *save = NULL;
		for (char *t = strtok_r(s + tl + 1, ";", &save); t && !hit; t = strtok_r(NULL, ";", &save))
			hit = !strcmp(trim(t), id);
	}
	fclose(f);
	return hit;
}

/* shared-mime-info's subclasses: a type's parents (application/x-java-archive: application/zip) */
static char **sub_pairs;   /* (child, parent, child, parent...) */
static int nsub, sub_loaded;

static void load_subclasses(void)
{
	if (sub_loaded)
		return;
	sub_loaded = 1;
	FILE *f = fopen("/usr/share/mime/subclasses", "r");
	char line[512], c[256], par[256];
	int cap = 0;
	while (f && fgets(line, sizeof line, f)) {
		if (sscanf(line, "%255s %255s", c, par) != 2)
			continue;
		if (nsub == cap) {
			cap = cap ? cap * 2 : 512;
			char **np = realloc(sub_pairs, (size_t)cap * 2 * sizeof *np);
			if (!np)
				break;
			sub_pairs = np;
		}
		sub_pairs[nsub * 2] = strdup(c);
		sub_pairs[nsub * 2 + 1] = strdup(par);
		if (sub_pairs[nsub * 2] && sub_pairs[nsub * 2 + 1])
			nsub++;
	}
	if (f)
		fclose(f);
}

static const MimeApp *direct_default(const char *type)
{
	char files[48][1100];
	int n = list_files(files, 48);
	for (int i = 0; i < n; i++) {
		const MimeApp *a = listed(files[i], "Default Applications", type);
		if (a)
			return a;
	}
	for (int i = 0; i < n; i++) {   /* (then the programs the files add for it) */
		const MimeApp *a = listed(files[i], "Added Associations", type);
		if (a)
			return a;
	}
	load();
	for (int i = 0; i < napps; i++)
		if (mime_opens(apps[i], type) && !removed(type, apps[i]->id))
			return apps[i];
	return NULL;
}

/* the type's own, else its parents' (a .jar: whatever opens .zip files), else text/plain's for text */
static const MimeApp *inherited(const char *type, int depth)
{
	const MimeApp *a = direct_default(type);
	if (!a && strcmp(canonical(type), type))
		a = direct_default(canonical(type));
	if (a || depth > 4)
		return a;
	load_subclasses();
	const char *t = canonical(type);
	for (int i = 0; i < nsub && !a; i++)
		if (!strcmp(sub_pairs[i * 2], t) && strcmp(sub_pairs[i * 2 + 1], "application/octet-stream"))
			a = inherited(sub_pairs[i * 2 + 1], depth + 1);
	return a;
}

const MimeApp *mime_default(const char *type)
{
	const MimeApp *a = inherited(type, 0);
	if (!a && !strncmp(type, "text/", 5) && strcmp(type, "text/plain"))
		a = direct_default("text/plain");
	return a;
}

/* the user's mimeapps.list read in, a line each (malloc'd); how many */
static int read_lines(const char *path, char ***out)
{
	FILE *f = fopen(path, "r");
	char **v = NULL, line[8192];
	int n = 0;
	while (f && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		char **nv = realloc(v, (size_t)(n + 1) * sizeof *nv);
		if (!nv)
			break;
		v = nv;
		if ((v[n] = strdup(line)))
			n++;
	}
	if (f)
		fclose(f);
	*out = v;
	return n;
}

static int write_lines(const char *path, char **v, int n)
{
	char dir[1100], tmp[1200];
	snprintf(dir, sizeof dir, "%s", path);
	char *sl = strrchr(dir, '/');
	if (sl) {
		*sl = 0;
		mkdir(dir, 0755);
	}
	snprintf(tmp, sizeof tmp, "%s.%d.tmp", path, (int)getpid());
	FILE *f = fopen(tmp, "w");
	if (!f)
		return -1;
	for (int i = 0; i < n; i++)
		if (v[i])
			fprintf(f, "%s\n", v[i]);
	int ok = fflush(f) == 0 && fsync(fileno(f)) == 0;
	ok = fclose(f) == 0 && ok;
	if (!ok || rename(tmp, path) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

static void free_lines(char **v, int n)
{
	for (int i = 0; i < n; i++)
		free(v[i]);
	free(v);
}

/* the line's key when it's "key=...", else NULL (into buf) */
static const char *key_of(const char *line, char *buf, size_t n)
{
	const char *eq = strchr(line, '=');
	if (!eq || *line == '#' || *line == '[')
		return NULL;
	snprintf(buf, n, "%.*s", (int)(eq - line), line);
	char *t = trim(buf);
	memmove(buf, t, strlen(t) + 1);
	return buf;
}

/* in section `sec`, each type's line made "type=id;" + (keep: the others it had, id taken out of them) */
static int set_in(char ***pv, int *pn, const char *sec, const char *const *types, int nt, const char *id, int keep)
{
	char **v = *pv;
	int n = *pn, start = -1, end = n;
	char head[128];
	snprintf(head, sizeof head, "[%s]", sec);
	for (int i = 0; i < n; i++) {
		const char *t = v[i];
		while (isspace((unsigned char)*t))
			t++;
		if (*t == '[') {
			if (start >= 0) {
				end = i;
				break;
			}
			if (!strncmp(t, head, strlen(head)))
				start = i;
		}
	}
	char **nv = realloc(v, (size_t)(n + nt + 2) * sizeof *nv);   /* (room for the head, and a line each) */
	if (!nv)
		return -1;
	v = nv;
	if (start < 0) {   /* (no such section: one at the end) */
		if (n && *v[n - 1])
			v[n++] = strdup("");
		start = n;
		v[n++] = strdup(head);
		end = n;
	}
	for (int k = 0; k < nt; k++) {
		char line[8192];
		int at = -1;
		for (int i = start + 1; i < end && at < 0; i++) {
			char kb[512];
			const char *key = v[i] ? key_of(v[i], kb, sizeof kb) : NULL;
			if (key && !strcmp(key, types[k]))
				at = i;
		}
		int len = snprintf(line, sizeof line, "%s=%s;", types[k], id);
		if (keep && at >= 0) {   /* (the others it listed, after it) */
			char old[8192], *save = NULL;
			snprintf(old, sizeof old, "%s", strchr(v[at], '=') + 1);
			for (char *a = strtok_r(old, ";", &save); a; a = strtok_r(NULL, ";", &save)) {
				a = trim(a);
				if (*a && strcmp(a, id) && len < (int)sizeof line - 1)
					len += snprintf(line + len, sizeof line - (size_t)len, "%s;", a);
			}
		}
		char *dup = strdup(line);
		if (!dup) {   /* (the list moved when it grew: the caller's is this one now) */
			*pv = v;
			*pn = n;
			return -1;
		}
		if (at >= 0) {
			free(v[at]);
			v[at] = dup;
		} else {   /* (a new line at the end of the section) */
			memmove(&v[end + 1], &v[end], (size_t)(n - end) * sizeof *v);
			v[end] = dup;
			end++;
			n++;
		}
	}
	*pv = v;
	*pn = n;
	return 0;
}

static void user_list(char *out, size_t n)
{
	char ch[1024];
	config_home(ch, sizeof ch);
	snprintf(out, n, "%s/mimeapps.list", ch);
}

int mime_set_default(const char *const *types, int n, const char *id)
{
	if (!mime_app(id) || n <= 0)
		return -1;
	char path[1100];
	user_list(path, sizeof path);
	char **v;
	int nl = read_lines(path, &v);
	int r = set_in(&v, &nl, "Default Applications", types, n, id, 0);
	if (r == 0)   /* (as GIO does: it's among the programs for the type, first) */
		r = set_in(&v, &nl, "Added Associations", types, n, id, 1);
	if (r == 0)
		r = write_lines(path, v, nl);
	free_lines(v, nl);
	return r;
}

/* the user's defaults naming programs that aren't installed; clean: those names taken out (a line with none left
   goes) */
static int broken(char *example, size_t en, int clean)
{
	char path[1100];
	user_list(path, sizeof path);
	char **v;
	int n = read_lines(path, &v), in = 0, count = 0;
	if (example && en)
		*example = 0;
	for (int i = 0; i < n; i++) {
		const char *t = v[i];
		while (isspace((unsigned char)*t))
			t++;
		if (*t == '[') {
			in = !strncmp(t, "[Default Applications]", 22);
			continue;
		}
		char kb[512];
		const char *key = in ? key_of(v[i], kb, sizeof kb) : NULL;
		if (!key)
			continue;
		char ids[8192], line[8192], *save = NULL;
		snprintf(ids, sizeof ids, "%s", strchr(v[i], '=') + 1);
		int len = snprintf(line, sizeof line, "%s=", key), bad = 0, good = 0;
		for (char *a = strtok_r(ids, ";", &save); a; a = strtok_r(NULL, ";", &save)) {
			a = trim(a);
			if (!*a)
				continue;
			if (!mime_app(a)) {
				if (!bad && example && en && !*example)
					snprintf(example, en, "%s", a);
				bad = 1;
			} else if (len < (int)sizeof line - 1) {
				len += snprintf(line + len, sizeof line - (size_t)len, "%s;", a);
				good = 1;
			}
		}
		if (!bad)
			continue;
		count++;
		if (clean) {
			free(v[i]);
			v[i] = good ? strdup(line) : NULL;   /* (NULL: the line goes when written) */
		}
	}
	int r = clean && count ? write_lines(path, v, n) : 0;
	free_lines(v, n);
	return r < 0 ? -1 : count;
}

int mime_broken(char *example, size_t n)
{
	return broken(example, n, 0);
}

int mime_clean_broken(void)
{
	return broken(NULL, 0, 1);
}

/* ---------- the types ---------- */

static int cmp_str(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

int mime_all_types(const char *const **out)
{
	load();
	if (!all_types) {
		int cap = 0;
		for (int i = 0; i < napps; i++)
			for (int k = 0; k < apps[i]->ntypes; k++) {
				const char *t = canonical(apps[i]->types[k]);   /* (each type once, by its own name) */
				if (!strchr(t, '/') || !strncmp(t, "x-content/", 10) || !strncmp(t, "application/x-extension-", 24))
					continue;
				if (nall_types == cap) {
					cap = cap ? cap * 2 : 256;
					char **nv = realloc(all_types, (size_t)cap * sizeof *nv);
					if (!nv)
						break;
					all_types = nv;
				}
				if ((all_types[nall_types] = strdup(t)))
					nall_types++;
			}
		if (nall_types)
			qsort(all_types, (size_t)nall_types, sizeof *all_types, cmp_str);
		int k = 0;   /* (each once) */
		for (int i = 0; i < nall_types; i++) {
			if (k && !strcmp(all_types[k - 1], all_types[i]))
				free(all_types[i]);
			else
				all_types[k++] = all_types[i];
		}
		nall_types = k;
	}
	*out = (const char *const *)all_types;
	return nall_types;
}

/* the descriptions and extensions, looked up once each */
typedef struct { char *type, *desc, *ext; } TypeText;
static TypeText *texts;
static int ntexts;

static char *describe(const char *type)
{
	if (!strncmp(type, "x-scheme-handler/", 17)) {   /* (as Windows named them: "URL: http") */
		char out[160];
		snprintf(out, sizeof out, _("URL: %s"), type + 17);
		return strdup(out);
	}
	char path[512];
	snprintf(path, sizeof path, "/usr/share/mime/%s.xml", type);
	FILE *f = fopen(path, "r");
	if (!f)
		return NULL;
	char full[32], lang[16];
	lang_codes(full, sizeof full, lang, sizeof lang);
	char line[1024], plain[256] = "", by_full[256] = "", by_lang[256] = "";
	while (fgets(line, sizeof line, f)) {
		char *c = strstr(line, "<comment");
		if (!c)
			continue;
		char *gt = strchr(c, '>'), *end = gt ? strstr(gt, "</comment>") : NULL;
		if (!gt || !end)
			continue;
		char text[256];
		snprintf(text, sizeof text, "%.*s", (int)(end - gt - 1), gt + 1);
		static const char *const ents[][2] = {{"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"}};
		for (char *a = strchr(text, '&'); a; a = strchr(a + 1, '&'))   /* (the XML's escapes, undone) */
			for (size_t k = 0; k < sizeof ents / sizeof *ents; k++) {
				size_t el = strlen(ents[k][0]);
				if (!strncmp(a, ents[k][0], el)) {
					*a = ents[k][1][0];
					memmove(a + 1, a + el, strlen(a + el) + 1);
					break;
				}
			}
		char *attr = strstr(c, "xml:lang=\"");
		if (!attr || attr > gt) {
			if (!*plain)
				snprintf(plain, sizeof plain, "%s", text);
		} else {
			attr += 10;
			size_t al = strcspn(attr, "\"");
			if (*full && strlen(full) == al && !strncmp(attr, full, al))
				snprintf(by_full, sizeof by_full, "%s", text);
			else if (*lang && strlen(lang) == al && !strncmp(attr, lang, al))
				snprintf(by_lang, sizeof by_lang, "%s", text);
		}
	}
	fclose(f);
	const char *d = *by_full ? by_full : *by_lang ? by_lang : plain;
	if (!*d)
		return NULL;
	char *out = strdup(d);   /* (first letter up, as Windows wrote them) */
	if (out && islower((unsigned char)out[0]))
		out[0] = (char)toupper((unsigned char)out[0]);
	return out;
}

/* globs2 ("weight:type:pattern", the heaviest first): the first plain "*.ext" of each type */
static char **ext_type, **ext_ext;
static int next, ext_loaded;

static void load_exts(void)
{
	if (ext_loaded)
		return;
	ext_loaded = 1;
	FILE *f = fopen("/usr/share/mime/globs2", "r");
	char line[512];
	int cap = 0;
	while (f && fgets(line, sizeof line, f)) {
		if (*line == '#')
			continue;
		line[strcspn(line, "\n")] = 0;
		char *c1 = strchr(line, ':'), *c2 = c1 ? strchr(c1 + 1, ':') : NULL;
		if (!c2 || strncmp(c2 + 1, "*.", 2) || strpbrk(c2 + 3, "*?[:"))
			continue;
		*c2 = 0;
		char *flags = strchr(c2 + 3, ':');   /* (":cs" and the like, after the pattern) */
		if (flags)
			*flags = 0;
		int seen = 0;
		for (int i = 0; i < next && !seen; i++)
			seen = !strcmp(ext_type[i], c1 + 1);
		if (seen)
			continue;
		if (next == cap) {
			cap = cap ? cap * 2 : 512;
			char **a = realloc(ext_type, (size_t)cap * sizeof *a), **b = a ? realloc(ext_ext, (size_t)cap * sizeof *b) : NULL;
			if (a)
				ext_type = a;
			if (!a || !b)
				break;
			ext_ext = b;
		}
		ext_type[next] = strdup(c1 + 1);
		ext_ext[next] = strdup(c2 + 3);
		if (ext_type[next] && ext_ext[next])
			next++;
	}
	if (f)
		fclose(f);
}

static TypeText *text_of(const char *type)
{
	for (int i = 0; i < ntexts; i++)
		if (!strcmp(texts[i].type, type))
			return &texts[i];
	TypeText *nt = realloc(texts, (size_t)(ntexts + 1) * sizeof *nt);
	if (!nt)
		return NULL;
	texts = nt;
	TypeText *t = &texts[ntexts];
	t->type = strdup(type);
	if (!t->type)
		return NULL;
	t->desc = describe(type);
	load_exts();
	t->ext = NULL;
	for (int i = 0; i < next && !t->ext; i++)
		if (!strcmp(ext_type[i], type))
			t->ext = ext_ext[i];
	ntexts++;
	return t;
}

const char *mime_describe(const char *type)
{
	TypeText *t = text_of(type);
	return t && t->desc ? t->desc : type;
}

const char *mime_comment(const char *type)
{
	TypeText *t = text_of(type);
	return t ? t->desc : NULL;
}

const char *mime_extension(const char *type)
{
	TypeText *t = text_of(type);
	return t && t->ext ? t->ext : "";
}

/* ---------- the terminal ---------- */

static void terminals_list(char *out, size_t n)
{
	char ch[1024];
	config_home(ch, sizeof ch);
	snprintf(out, n, "%s/xdg-terminals.list", ch);
}

void mime_terminal_id(char *out, size_t n)
{
	char path[1100], line[512];
	*out = 0;
	terminals_list(path, sizeof path);
	FILE *f = fopen(path, "r");
	while (f && fgets(line, sizeof line, f)) {
		line[strcspn(line, "#\n")] = 0;
		char *s = trim(line);
		if (!*s || *s == '-')   /* ("-id": one not to use) */
			continue;
		s[strcspn(s, ":")] = 0;   /* (":action": the id alone) */
		snprintf(out, n, "%s", s);
		break;
	}
	if (f)
		fclose(f);
}

int mime_set_terminal(const char *id)
{
	char path[1100];
	terminals_list(path, sizeof path);
	char **v;
	int n = read_lines(path, &v);
	for (int i = 0; i < n; i++) {   /* (this one where it was taken out: it goes first) */
		char t[512];
		snprintf(t, sizeof t, "%s", v[i]);
		t[strcspn(t, "#:")] = 0;
		char *k = trim(t);
		if (*k && *k != '-' && (!*id || !strcmp(k, id))) {   /* (automatic: no choice left; else the rest after it) */
			free(v[i]);
			v[i] = NULL;
		}
	}
	char **nv = realloc(v, (size_t)(n + 2) * sizeof *nv);
	if (!nv) {
		free_lines(v, n);
		return -1;
	}
	v = nv;
	if (*id) {
		memmove(&v[1], &v[0], (size_t)n * sizeof *v);
		v[0] = strdup(id);
		n++;
	}
	int r = write_lines(path, v, n);
	free_lines(v, n);
	return r;
}

/* Exec without its field codes (%f, %U...: nothing to open) */
static void strip_codes(const char *exec, char *out, size_t n)
{
	size_t o = 0;
	for (const char *s = exec; *s && o + 1 < n; s++) {
		if (*s == '%' && s[1]) {
			if (s[1] == '%')
				out[o++] = '%';
			s++;
			continue;
		}
		out[o++] = *s;
	}
	out[o] = 0;
	char *t = trim(out);
	memmove(out, t, strlen(t) + 1);
}

void mime_terminal(char *out, size_t n)
{
	char id[256];
	mime_terminal_id(id, sizeof id);
	const MimeApp *a = *id ? mime_app(id) : NULL;
	if (a) {
		strip_codes(a->exec, out, n);
		if (*out)
			return;
	}
	const char *t = getenv("TERMINAL");
	snprintf(out, n, "%s", t && *t ? t : "deskpad-cmd");   /* (Deskpad's own: Command Prompt) */
}

/* ---------- starting a program ---------- */

/* the Exec line in words, as the spec says: its string escapes undone, then split at spaces, "..." kept
   whole (\" \` \$ \\ inside them); quoted: which words had quotes (may be NULL) */
static int exec_words(const char *exec, char words[][1024], char *quoted, int max)
{
	char un[4096];
	size_t o = 0;
	for (const char *s = exec; *s && o + 1 < sizeof un; s++) {
		if (*s == '\\' && s[1] && strchr("stnr\\", s[1])) {
			s++;
			un[o++] = *s == 's' ? ' ' : *s == 't' ? '\t' : *s == 'n' ? '\n' : *s == 'r' ? '\r' : '\\';
		} else
			un[o++] = *s;
	}
	un[o] = 0;
	int n = 0;
	const char *p = un;
	while (*p && n < max) {
		while (isspace((unsigned char)*p))
			p++;
		if (!*p)
			break;
		size_t w = 0;
		int quoted_now = 0, had = 0;
		while (*p && (quoted_now || !isspace((unsigned char)*p))) {
			if (*p == '"') {
				quoted_now = !quoted_now;
				had = 1;
				p++;
				continue;
			}
			if (quoted_now && *p == '\\' && p[1] && strchr("\"`$\\", p[1]))
				p++;
			if (w + 1 < 1024)
				words[n][w++] = *p;
			p++;
		}
		words[n][w] = 0;
		if (quoted)
			quoted[n] = (char)had;
		n++;
	}
	return n;
}

/* the word that's a shell's script (sh -c "..."), or -1: the files go to it as its arguments, never into its text */
static int shell_script(char words[][1024], int nw)
{
	static const char *const shells[] = {"sh", "bash", "dash", "zsh", "ksh", "mksh", "ash", "busybox"};
	const char *base = strrchr(words[0], '/');
	base = base ? base + 1 : words[0];
	int shell = 0;
	for (size_t k = 0; k < sizeof shells / sizeof *shells; k++)
		shell |= !strcmp(base, shells[k]);
	int i = !strcmp(base, "busybox") && nw > 1 && !strcmp(words[1], "sh") ? 2 : 1;
	for (; shell && i < nw - 1 && words[i][0] == '-' && strcmp(words[i], "--"); i++)
		if (words[i][1] != '-' && strchr(words[i] + 1, 'c'))   /* (-c, -ec, -lc...) */
			return i + 1;
	return -1;
}

static int has_code(const char *w, const char *codes)
{
	for (; *w; w++)
		if (*w == '%' && w[1] && (w++, strchr(codes, *w)))
			return 1;
	return 0;
}

static void start(char **argv)   /* (on its own: a double fork, nothing to wait for) */
{
	pid_t p = fork();
	if (p == 0) {
		if (fork() == 0) {
			setsid();
			execvp(argv[0], argv);
			_exit(127);
		}
		_exit(0);
	}
	if (p > 0)
		waitpid(p, NULL, 0);
}

/* a shell script's %f/%F... as references to its arguments from `first` on ("${3}"), quoted to suit where they
   stand in it ('...' and "..." followed as the shell would) */
static void script_refs(const char *w, char *out, size_t size, int first, int one, int nlist)
{
	size_t o = 0;
	char state = 0;   /* (0, '\'' or '"') */
	for (const char *s = w; *s && o + 1 < size; s++) {
		if (*s == '%' && s[1] && strchr("fuFU", s[1])) {
			int from = s[1] == 'f' || s[1] == 'u' ? first : first + one, k = s[1] == 'f' || s[1] == 'u' ? one : nlist;
			s++;
			if (!k)
				continue;
			char ref[32];
			const char *pre = state == '\'' ? "'\"" : state == '"' ? "" : "\"";
			const char *post = state == '\'' ? "\"'" : state == '"' ? "" : "\"";
			o += (size_t)snprintf(out + o, size - o, "%s", pre);
			for (int i = 0; i < k && o + 1 < size; i++) {
				snprintf(ref, sizeof ref, "%s${%d}", i ? "\" \"" : "", from + i);
				o += (size_t)snprintf(out + o, size - o, "%s", ref);
			}
			if (o + 1 < size)
				o += (size_t)snprintf(out + o, size - o, "%s", post);
			continue;
		}
		if (*s == '%' && s[1]) {   /* (%% is a %; the other codes mean nothing in a script) */
			if (*++s == '%')
				out[o++] = '%';
			continue;
		}
		out[o++] = *s;
		if (state != '\'' && *s == '\\' && s[1] && o + 1 < size)
			out[o++] = *++s;
		else if (!state && (*s == '\'' || *s == '"'))
			state = *s;
		else if (state && *s == state)
			state = 0;
	}
	out[o < size ? o : size - 1] = 0;
}

/* one start: the words with the field codes filled in (file: for %f/%u; files: for %F/%U) */
static void start_with(const MimeApp *a, char words[][1024], const char *quoted, int nw, const char *file,
                       const char *const *files, int nf)
{
	char *argv[600], expanded[64][1024];
	static char script[16384];
	int n = 0, ne = 0, used = 0, at_script = -1;
	char term[1024], shcmd[1200];
	if (a->terminal) {   /* (the terminal's command is a shell line of the user's: sh runs it, the rest as words) */
		mime_terminal(term, sizeof term);
		snprintf(shcmd, sizeof shcmd, "exec %s -e \"$@\"", term);
		argv[n++] = "sh";
		argv[n++] = "-c";
		argv[n++] = shcmd;
		argv[n++] = "sh";
	}
	int sw = shell_script(words, nw);
	for (int i = 0; i < nw && n < 290; i++) {
		const char *w = words[i];
		if (i == sw && has_code(w, "fuFU")) {   /* (filled in below, once its arguments are counted) */
			at_script = n;
			argv[n++] = NULL;
			used = 1;
			continue;
		}
		if (!quoted[i] && (!strcmp(w, "%F") || !strcmp(w, "%U"))) {
			used = 1;
			for (int k = 0; k < nf && n < 290; k++)
				argv[n++] = (char *)files[k];
			continue;
		}
		if (!quoted[i] && (!strcmp(w, "%f") || !strcmp(w, "%u"))) {
			used = 1;
			if (file)
				argv[n++] = (char *)file;
			continue;
		}
		if (!quoted[i] && !strcmp(w, "%i")) {
			if (*a->icon && n < 289) {
				argv[n++] = "--icon";
				argv[n++] = a->icon;
			}
			continue;
		}
		if (!strchr(w, '%')) {
			argv[n++] = (char *)w;
			continue;
		}
		if (ne >= 64)
			continue;
		/* a code inside a word: --file=%f. Inside quotes the spec has none (and that word may well reach a shell):
		   only %% is kept there */
		char *e = expanded[ne++];
		size_t o = 0;
		int other = 0;
		for (const char *s = w; *s && o + 1 < 1024; s++) {
			if (*s != '%' || !s[1]) {
				e[o++] = *s;
				other = 1;
				continue;
			}
			s++;
			int fu = (*s == 'f' || *s == 'u') && !quoted[i];
			used |= fu;
			const char *put = *s == '%' ? "%" : fu && file ? file : *s == 'c' && !quoted[i] ? a->name : "";
			other |= *s == '%';
			while (*put && o + 1 < 1024)
				e[o++] = *put++;
		}
		e[o] = 0;
		if (*e || other)   /* (a word that was nothing but a code with nothing to give, %k or %m: none at all) */
			argv[n++] = e;
		else
			ne--;
	}
	if (at_script >= 0) {   /* (sh -c "script" $0 $1...: the files after the words already there) */
		int one = has_code(words[sw], "fu") && file ? 1 : 0, nlist = has_code(words[sw], "FU") ? nf : 0;
		if (n == at_script + 1)
			argv[n++] = "sh";   /* ($0) */
		int first = n - (at_script + 1);
		if (one)
			argv[n++] = (char *)file;
		for (int k = 0; k < nlist && n < 590; k++)
			argv[n++] = (char *)files[k];
		nlist = n - first - (at_script + 1) - one;
		script_refs(words[sw], script, sizeof script, first, one, nlist);
		argv[at_script] = script;
	}
	/* (Exec= with no %f/%F/%u/%U — e.g. OpenJDK's "java -jar": append the file) */
	if (!used && file && n < 590)
		argv[n++] = (char *)file;
	argv[n] = NULL;
	if (n > (a->terminal ? 4 : 0))
		start(argv);
}

int mime_launch(const MimeApp *a, const char *const *files, int n)
{
	static char words[128][1024];
	char quoted[128];
	int nw = a && a->exec ? exec_words(a->exec, words, quoted, 128) : 0;
	if (!nw || !config_in_path(words[0]))
		return -1;
	int multi = 0, sw = shell_script(words, nw);
	for (int i = 0; i < nw; i++)
		multi |= !quoted[i] && (!strcmp(words[i], "%F") || !strcmp(words[i], "%U"));
	multi |= sw >= 0 && has_code(words[sw], "FU");
	if (!multi && n > 1)   /* (one file at a time: %f/%u, or no field code at all) */
		for (int i = 0; i < n; i++)
			start_with(a, words, quoted, nw, files[i], files, n);
	else
		start_with(a, words, quoted, nw, n ? files[0] : NULL, files, n);
	return 0;
}

int mime_add_command(const char *type, const char *command, char *id, size_t n)
{
	char words[2][1024];
	if (exec_words(command, words, NULL, 1) < 1 || !config_in_path(words[0]))
		return -1;
	const char *base = strrchr(words[0], '/');
	base = base ? base + 1 : words[0];
	char slug[64];
	size_t o = 0;
	for (const char *s = base; *s && o + 1 < sizeof slug; s++)
		slug[o++] = isalnum((unsigned char)*s) ? (char)tolower((unsigned char)*s) : '-';
	slug[o] = 0;
	char dirs[1][1024], dir[1100], path[1400];
	data_dirs(dirs, 1);
	snprintf(dir, sizeof dir, "%s/applications", dirs[0]);
	for (char *s = dir + 1; *s; s++)
		if (*s == '/') {
			*s = 0;
			mkdir(dir, 0755);
			*s = '/';
		}
	mkdir(dir, 0755);
	for (int i = 1; i < 1000; i++) {   /* (a name not taken yet) */
		snprintf(id, n, i == 1 ? "deskpad-%s.desktop" : "deskpad-%s-%d.desktop", slug, i);
		snprintf(path, sizeof path, "%s/%s", dir, id);
		if (access(path, F_OK) != 0)
			break;
	}
	FILE *f = fopen(path, "w");
	if (!f)
		return -1;
	int has_code = strstr(command, "%f") || strstr(command, "%F") || strstr(command, "%u") || strstr(command, "%U");
	/* (as the file's own escapes have it: a \\ for a backslash; a line break pasted in is a space, not a key) */
	char name[1024], exec[2048];
	size_t no = 0, eo = 0;
	for (const char *c = command; *c && eo + 3 < sizeof exec; c++) {
		char ch = (unsigned char)*c < 0x20 ? ' ' : *c;
		if (no + 1 < sizeof name)
			name[no++] = ch;
		if (ch == '\\')
			exec[eo++] = '\\';
		exec[eo++] = ch;
	}
	name[no] = exec[eo] = 0;
	fprintf(f, "[Desktop Entry]\nType=Application\nName=%s\nExec=%s%s\nMimeType=%s;\nNoDisplay=true\n"
	        "Icon=application-x-executable\nComment=Made in Deskpad's Open With\n", name, exec, has_code ? "" : " %f", type);
	int ok = fclose(f) == 0;
	mime_reload();
	return ok ? 0 : -1;
}
