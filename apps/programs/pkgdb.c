/* What pacman knows: the installed packages, read from its local database (each one's desc and files, plain
 * text), and the rest asked of pacman (and of yay for the AUR) in its plain output. Anything under
 * DESKPAD_SYSROOT instead of / (tests). */
#define _GNU_SOURCE
#include "programs.h"
#include "config.h"
#include "mime.h"
#include "sys.h"
#include "util.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static const PkgList *idx_of;   /* (pkgs_find's index: which list it was made for) */

void pkgs_free(PkgList *l)
{
	if (idx_of == l)   /* (a new list may come to the same place, as long: the index is made again for it) */
		idx_of = NULL;
	for (int i = 0; i < l->n; i++) {
		free(l->v[i].desc);
		free(l->v[i].app);
		free(l->v[i].icon);
	}
	free(l->v);
	memset(l, 0, sizeof *l);
}

Pkg *pkgs_add(PkgList *l)
{
	if (l->n == l->cap) {
		int cap = l->cap ? l->cap * 2 : 64;
		Pkg *v = realloc(l->v, (size_t)cap * sizeof *v);
		if (!v)
			return NULL;
		l->v = v, l->cap = cap;
	}
	Pkg *p = &l->v[l->n++];
	memset(p, 0, sizeof *p);
	return p;
}

static const char *sysroot(void)
{
	const char *r = getenv("DESKPAD_SYSROOT");
	return r && *r ? r : "";
}

const char *pkgdb_helper(void)
{
	static char h[PATH_MAX];
	const char *dir = getenv("DESKPAD_HELPER_DIR");
	snprintf(h, sizeof h, "%s/deskpad-packages-helper", dir && *dir ? dir : DESKPAD_LIBDIR);
	return h;
}

int pkgdb_has(const char *prog)
{
	return config_in_path(prog);
}

int has_text(const char *s)
{
	while (s && *s) {
		if (*s != ' ' && *s != '\t' && *s != '\r' && *s != '\n')
			return 1;
		s++;
	}
	return 0;
}

void pkgdb_strip_color(char *s)   /* (ESC [ ... letter: gone) */
{
	char *o = strchr(s, '\033');   /* (libc's search, a vector at a time, to the first: mostly there's none) */
	if (!o)
		return;
	for (char *p = o; *p; p++) {
		if (*p == '\033' && p[1] == '[') {
			p += 2;
			while (*p && !((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')))
				p++;
			if (!*p)
				break;
			continue;
		}
		*o++ = *p;
	}
	*o = 0;
}

char *pkgdb_line(char **rest)
{
	char *ln = *rest;
	if (!ln || !*ln)
		return NULL;
	*rest = ln + strcspn(ln, "\n");
	if (**rest)
		*(*rest)++ = 0;
	return ln;
}

char *pkgdb_run(char *const argv[], int *status)
{
	int fd[2];
	if (status)
		*status = -1;
	if (pipe2(fd, O_CLOEXEC))
		return NULL;
	pid_t pid = fork();
	if (pid < 0) {
		close(fd[0]), close(fd[1]);
		return NULL;
	}
	if (pid == 0) {
		dup2(fd[1], 1);
		int nul = open("/dev/null", O_RDWR);
		if (nul >= 0) {
			dup2(nul, 0), dup2(nul, 2);
			if (nul > 2)
				close(nul);
		}
		close(fd[0]), close(fd[1]);
		setenv("LC_ALL", "C.UTF-8", 1);   /* (read here: English, as it's parsed) */
		execvp(argv[0], argv);
		_exit(127);
	}
	close(fd[1]);
	size_t n = 0, cap = 4096;
	char *out = malloc(cap);
	for (ssize_t r; out;) {
		if (n + 4096 + 1 > cap) {
			char *t = realloc(out, cap *= 2);
			if (!t) {
				free(out);
				out = NULL;
				break;
			}
			out = t;
		}
		r = read(fd[0], out + n, 4096);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			break;
		n += (size_t)r;
	}
	close(fd[0]);
	int st = 0;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
		;
	if (status)
		*status = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
	if (out) {
		out[n] = 0;
		pkgdb_strip_color(out);
	}
	return out;
}

/* ---------- the local database ---------- */

/* a desc file's sections: %NAME%, then its values a line each, a blank line after */
static void read_desc(const char *path, Pkg *p)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return;
	char line[1024], sec[32] = "";
	p->explicit_ = 1;   /* (no %REASON%: installed on its own) */
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\n")] = 0;
		if (!*line) {
			*sec = 0;
			continue;
		}
		if (*line == '%') {
			snprintf(sec, sizeof sec, "%.31s", line);
			continue;
		}
		if (!strcmp(sec, "%NAME%"))
			snprintf(p->name, sizeof p->name, "%.127s", line);
		else if (!strcmp(sec, "%VERSION%"))
			snprintf(p->version, sizeof p->version, "%.95s", line);
		else if (!strcmp(sec, "%DESC%") && !p->desc)
			p->desc = strdup(line);
		else if (!strcmp(sec, "%SIZE%"))
			p->size = atoll(line);
		else if (!strcmp(sec, "%INSTALLDATE%"))
			p->installed_on = (time_t)atoll(line);
		else if (!strcmp(sec, "%REASON%"))
			p->explicit_ = atoi(line) == 0;
	}
	fclose(f);
}

/* its Start menu entry: the .desktop file named as it is, or the first that's a program shown in menus. One that brings a
 * whole set of programs (LibreOffice, Deskpad itself) isn't any one of them: it goes by its own name */
static void read_files(const char *path, Pkg *p)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return;
	char line[PATH_MAX];
	const char *pre = "usr/share/applications/";
	size_t pl = strlen(pre);
	int n = 0, own = 0;
	while (!own && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\n")] = 0;
		size_t l = strlen(line);
		if (strncmp(line, pre, pl) || l < 9 || strcmp(line + l - 8, ".desktop") || strchr(line + pl, '/'))
			continue;
		const MimeApp *a = mime_app(line + pl);
		if (!a || a->hidden || !a->name || !*a->name)
			continue;
		size_t nl = strlen(p->name);
		own = l - pl - 8 == nl && !strncmp(line + pl, p->name, nl);
		if (n++ && !own)
			continue;
		free(p->app), free(p->icon);
		p->app = strdup(a->name);
		p->icon = a->icon && *a->icon ? strdup(a->icon) : NULL;
	}
	if (n > 3 && !own) {
		free(p->app), free(p->icon);
		p->app = strdup(p->name), p->icon = strdup(p->name);
	}
	fclose(f);
}

int pkgdb_installed(PkgList *out)
{
	char dir[PATH_MAX], path[PATH_MAX + 300];
	pkgdb_local_dir(dir, sizeof dir);
	DIR *d = opendir(dir);
	if (!d)
		return -1;
	struct dirent *e;
	while ((e = readdir(d))) {
		if (*e->d_name == '.')
			continue;
		snprintf(path, sizeof path, "%s/%s/desc", dir, e->d_name);
		if (access(path, R_OK))
			continue;
		Pkg *p = pkgs_add(out);
		if (!p)
			break;
		read_desc(path, p);
		if (!*p->name) {
			free(p->desc);
			p->desc = NULL;
			out->n--;
			continue;
		}
		snprintf(path, sizeof path, "%s/%s/files", dir, e->d_name);
		read_files(path, p);
		p->installed = 1;
	}
	closedir(d);
	/* where each came from: the repository listing it, else the AUR (or a file of one's own) */
	int sl_st = -1;
	char *sl = pkgdb_run((char *const[]){"pacman", "-Sl", "--color", "never", NULL}, &sl_st);
	for (int i = 0; i < out->n; i++)
		snprintf(out->v[i].repo, sizeof out->v[i].repo, sl && sl_st == 0 ? "aur" : "");
	for (char *rest = sl && sl_st == 0 ? sl : NULL, *ln; (ln = pkgdb_line(&rest));) {
		if (!strstr(ln, "[installed"))
			continue;
		char repo[32], name[128];
		if (sscanf(ln, "%31s %127s", repo, name) != 2)
			continue;
		Pkg *p = (Pkg *)pkgs_find(out, name);
		if (p)
			snprintf(p->repo, sizeof p->repo, "%s", repo);
	}
	free(sl);
	return 0;
}

/* ---------- groups ---------- */

static int group_add(Group **g, int *n, int *cap, const char *name)
{
	for (int i = 0; i < *n; i++)
		if (!strcmp((*g)[i].name, name))
			return i;
	if (*n == *cap) {
		int c = *cap ? *cap * 2 : 32;
		Group *t = realloc(*g, (size_t)c * sizeof *t);
		if (!t)
			return -1;
		*g = t, *cap = c;
	}
	Group *x = &(*g)[(*n)++];
	memset(x, 0, sizeof *x);
	snprintf(x->name, sizeof x->name, "%s", name);
	return *n - 1;
}

static int by_group_name(const void *a, const void *b)
{
	return strcmp(((const Group *)a)->name, ((const Group *)b)->name);
}

/* each "group package" line of pacman's: counted in (total or have) for its group (added when add) */
static void count_pairs(const char *o, Group **g, int *n, int *cap, int have)
{
	for (const char *ln = o; ln && *ln;) {
		const char *nx = strchr(ln, '\n');
		char a[96], b[128];
		if (sscanf(ln, "%95s %127s", a, b) == 2) {
			int i = -1;
			for (int k = 0; k < *n && i < 0; k++)
				if (!strcmp((*g)[k].name, a))
					i = k;
			if (i < 0 && !have)
				i = group_add(g, n, cap, a);
			if (i >= 0) {
				if (have)
					(*g)[i].have++;
				else
					(*g)[i].total++;
			}
		}
		ln = nx ? nx + 1 : NULL;
	}
}

/* pacman -Sg alone names the groups; -Sg with their names lists each one's packages; -Qg the installed ones' */
int pkgdb_groups(Group **out)
{
	*out = NULL;
	int n = 0, cap = 0;
	char *names = pkgdb_run((char *const[]){"pacman", "-Sg", NULL}, NULL);
	int nn = 0;
	for (const char *c = names; c && *c; c++)
		nn += *c == '\n';
	char **argv = names ? calloc((size_t)nn + 5, sizeof *argv) : NULL;
	if (argv) {
		int k = 0;
		argv[k++] = "pacman", argv[k++] = "-Sg", argv[k++] = "--";
		for (char *rest = names, *ln; (ln = pkgdb_line(&rest)) && k < nn + 4;) {
			ln[strcspn(ln, " \t")] = 0;
			if (*ln)
				argv[k++] = ln;
		}
		if (k > 3) {
			char *pairs = pkgdb_run(argv, NULL);
			count_pairs(pairs, out, &n, &cap, 0);
			free(pairs);
		}
		free(argv);
	}
	free(names);
	char *have = pkgdb_run((char *const[]){"pacman", "-Qg", NULL}, NULL);
	count_pairs(have, out, &n, &cap, 1);
	free(have);
	if (n)
		qsort(*out, (size_t)n, sizeof **out, by_group_name);
	return n;
}

int pkgdb_group_members(const char *group, PkgList *out)
{
	char *o = pkgdb_run((char *const[]){"pacman", "-Sg", "--", (char *)group, NULL}, NULL);
	for (char *rest = o, *ln; (ln = pkgdb_line(&rest));) {
		char g[96], p[128];
		if (sscanf(ln, "%95s %127s", g, p) != 2)
			continue;
		Pkg *x = pkgs_add(out);
		if (x)
			snprintf(x->name, sizeof x->name, "%s", p);
	}
	free(o);
	return out->n;
}

/* "Field : value" blocks, a blank line between packages */
void pkgdb_fill_info(PkgList *l)
{
	if (!l->n)
		return;
	char **argv = calloc((size_t)l->n + 4, sizeof *argv);
	if (!argv)
		return;
	int k = 0;
	argv[k++] = "pacman", argv[k++] = "-Si", argv[k++] = "--";
	for (int i = 0; i < l->n; i++)
		argv[k++] = l->v[i].name;
	char *o = pkgdb_run(argv, NULL);
	free(argv);
	char repo[32] = "";
	Pkg *cur = NULL;
	for (char *rest = o, *ln; (ln = pkgdb_line(&rest));) {
		char *colon = strstr(ln, " : ");
		if (!colon)
			continue;
		char key[40];
		snprintf(key, sizeof key, "%.*s", (int)(colon - ln), ln);
		for (char *e = key + strlen(key); e > key && e[-1] == ' ';)
			*--e = 0;
		const char *v = colon + 3;
		if (!strcmp(key, "Repository"))
			snprintf(repo, sizeof repo, "%s", v), cur = NULL;
		else if (!strcmp(key, "Name")) {
			cur = NULL;
			for (int i = 0; i < l->n && !cur; i++)
				if (!strcmp(l->v[i].name, v) && !l->v[i].desc)
					cur = &l->v[i];
			if (cur)
				snprintf(cur->repo, sizeof cur->repo, "%s", repo);
		} else if (cur && !strcmp(key, "Version"))
			snprintf(cur->version, sizeof cur->version, "%s", v);
		else if (cur && !strcmp(key, "Description") && !cur->desc)
			cur->desc = strdup(v);
	}
	free(o);
}

/* ---------- searching ---------- */

char **pkgdb_argv(const char *const *words)
{
	int n = 0;
	while (words[n])
		n++;
	char **argv = calloc((size_t)n + 1, sizeof *argv);
	for (int i = 0; argv && i < n; i++)
		if (!(argv[i] = strdup(words[i]))) {
			argv_free(argv);
			return NULL;
		}
	return argv;
}

char **pkgdb_check_argv(int aur)
{
	if (aur)
		return pkgdb_argv((const char *const[]){"yay", "-Qua", NULL});
	/* (checkupdates: against a fresh copy of the lists, without touching pacman's own) */
	return pkgdb_argv(pkgdb_has("checkupdates") ? (const char *const[]){"checkupdates", "--nocolor", NULL}
	                                            : (const char *const[]){"pacman", "-Qu", NULL});
}

int pkgdb_check_ok(int aur, int ok, int status, const char *out)
{
	/* (checkupdates: 0 updates, 2 none, else it couldn't tell; pacman -Qu and yay -Qua: 0 updates, 1 with no output none) */
	return ok || (!aur && pkgdb_has("checkupdates") ? status == 2 : status == 1 && !has_text(out));
}

/* the words as pacman's search wants them: each a regular expression, so what would be read as one escaped */
void words_of(Words *w, const char *typed)
{
	setf(w->text, sizeof w->text, "%s", typed);
	w->n = 0;
	char *save = NULL;
	for (char *t = strtok_r(w->text, " \t", &save); t && w->n < MAX_WORDS; t = strtok_r(NULL, " \t", &save))
		w->v[w->n++] = t;
}

int pkgdb_matches(const Pkg *p, const Words *w)
{
	for (int i = 0; i < w->n; i++)
		if (!strcasestr(p->name, w->v[i]) && !(p->desc && strcasestr(p->desc, w->v[i])))
			return 0;
	return 1;
}

char **pkgdb_all_argv(void)
{
	return pkgdb_argv((const char *const[]){"pacman", "-Ss", "--color", "never", NULL});
}

char **pkgdb_aur_argv(const Words *w)   /* (yay colours only a terminal's output: it's stripped anyway) */
{
	const char *argv[MAX_WORDS + 4] = {"yay", "-Ssa", "--"};
	for (int i = 0; i < w->n; i++)
		argv[3 + i] = w->v[i];
	return pkgdb_argv(argv);
}

long long pkgdb_synced(void)
{
	char dir[PATH_MAX];
	struct stat st;
	snprintf(dir, sizeof dir, "%s/var/lib/pacman/sync", sysroot());
	return stat(dir, &st) == 0 ? st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec : 0;
}

/* a package by its name: a sorted index of the list (made again when the list isn't the one it was made for) */
static const Pkg *idx_v;
static int idx_n, *idx;

static int by_name_at(const void *a, const void *b)
{
	return strcmp(idx_v[*(const int *)a].name, idx_v[*(const int *)b].name);
}

const Pkg *pkgs_find(const PkgList *l, const char *name)
{
	if (!l || !l->n)
		return NULL;
	if (idx_of != l || idx_v != l->v || idx_n != l->n) {
		int *t = realloc(idx, (size_t)l->n * sizeof *t);
		if (!t)
			return NULL;
		idx = t;
		for (int i = 0; i < l->n; i++)
			idx[i] = i;
		idx_of = l, idx_v = l->v, idx_n = l->n;
		qsort(idx, (size_t)l->n, sizeof *idx, by_name_at);
	}
	int lo = 0, hi = l->n - 1;
	while (lo <= hi) {
		int mid = (lo + hi) / 2, c = strcmp(name, l->v[idx[mid]].name);
		if (!c)
			return &l->v[idx[mid]];
		if (c < 0)
			hi = mid - 1;
		else
			lo = mid + 1;
	}
	return NULL;
}

/* "repo/name version [(groups)] [(+votes popularity)] [(Out-of-date...)] [[installed...]|(Installed...)]", then the
   description indented on the next line */
void pkgdb_parse_search(const char *out, PkgList *l, const PkgList *installed)
{
	char *copy = out ? strdup(out) : NULL;
	Pkg *last = NULL;
	for (char *rest = copy, *ln; (ln = pkgdb_line(&rest));) {
		if (*ln == ' ' || *ln == '\t') {   /* (the description of the one before) */
			if (last && !last->desc)
				last->desc = strdup(ln + strspn(ln, " \t"));
			continue;
		}
		char *slash = strchr(ln, '/'), *sp = slash ? strchr(slash, ' ') : NULL;
		if (!slash || !sp || slash > sp)
			continue;
		Pkg *p = pkgs_add(l);
		if (!p)
			break;
		last = p;
		snprintf(p->repo, sizeof p->repo, "%.*s", (int)(slash - ln), ln);
		snprintf(p->name, sizeof p->name, "%.*s", (int)(sp - slash - 1), slash + 1);
		sscanf(sp + 1, "%95s", p->version);
		const char *votes = strstr(sp, "(+");
		if (votes)
			sscanf(votes + 2, "%d %lf", &p->votes, &p->popularity);
		p->out_of_date = strstr(sp, "Out-of-date") != NULL || strstr(sp, "Out of date") != NULL;
		const Pkg *have = pkgs_find(installed, p->name);
		p->installed = have != NULL || strstr(sp, "[installed") != NULL || strstr(sp, "(Installed") != NULL;
		if (have) {
			p->app = have->app ? strdup(have->app) : NULL;
			p->icon = have->icon ? strdup(have->icon) : NULL;
		}
	}
	free(copy);
}

void pkgdb_parse_updates(const char *out, PkgList *l, const char *repo)
{
	char *copy = out ? strdup(out) : NULL;
	for (char *rest = copy, *ln; (ln = pkgdb_line(&rest));) {
		char name[128], from[96], arrow[8], to[96];
		if (sscanf(ln, "%127s %95s %7s %95s", name, from, arrow, to) != 4 || strcmp(arrow, "->"))
			continue;
		Pkg *p = pkgs_add(l);
		if (!p)
			break;
		snprintf(p->name, sizeof p->name, "%s", name);
		snprintf(p->version, sizeof p->version, "%s", from);
		snprintf(p->newver, sizeof p->newver, "%s", to);
		snprintf(p->repo, sizeof p->repo, "%s", repo);
	}
	free(copy);
}

int pkgdb_needs_restart(const char *name)
{
	static const char *const prefix[] = {"linux", "nvidia", "mesa", "systemd", "glibc", "xorg-server", "amd-ucode",
	                                     "intel-ucode", "lib32-mesa", "vulkan-"};
	for (size_t i = 0; i < sizeof prefix / sizeof *prefix; i++)
		if (!strncmp(name, prefix[i], strlen(prefix[i])) &&
		    (strcmp(prefix[i], "linux") || !strncmp(name, "linux-", 6) || !strcmp(name, "linux")) &&
		    strncmp(name, "linux-api", 9) && strncmp(name, "linux-firmware-whence", 21))
			return 1;
	return 0;
}

long long pkgdb_download(const char *const *names, int n, int *count)
{
	if (count)
		*count = 0;
	char **argv = calloc((size_t)n + 6, sizeof *argv);   /* (all of them: a big group's hundreds too) */
	if (!argv)
		return -1;
	int k = 0;
	argv[k++] = "pacman";
	argv[k++] = "-Sp";
	argv[k++] = "--print-format";
	argv[k++] = "%n %s";
	argv[k++] = "--";
	for (int i = 0; i < n; i++)
		argv[k++] = (char *)names[i];
	int st;
	char *o = pkgdb_run(argv, &st);
	free(argv);
	long long total = 0;
	int c = 0;
	for (char *rest = o, *ln; (ln = pkgdb_line(&rest));) {
		char nm[128];
		long long s;
		if (sscanf(ln, "%127s %lld", nm, &s) == 2)
			total += s, c++;
	}
	free(o);
	if (count)
		*count = c;
	return st == 0 && c ? total : -1;
}

char *pkgdb_removes(const char *const *names, int n)
{
	static const char *const first[] = {"pacman", "-Rnsp", "--print-format", "%n", "--"};
	char **argv = calloc((size_t)n + 6, sizeof *argv);
	if (!argv)
		return NULL;
	int st, k = 0;
	for (; k < 5; k++)
		argv[k] = (char *)first[k];
	for (int i = 0; i < n; i++)
		argv[k++] = (char *)names[i];
	char *o = pkgdb_run(argv, &st);
	free(argv);
	if (st) {
		free(o);
		return NULL;
	}
	return o;
}

/* ---------- orphans and caches ---------- */

int pkgdb_orphans(char ***out)
{
	*out = NULL;
	int st = -1;
	char *o = pkgdb_run((char *const[]){"pacman", "-Qdtq", NULL}, &st);
	if (!o || st != 0) {   /* (pacman -Qdtq exits 1 when there are none) */
		free(o);
		return 0;
	}
	int n = 0, cap = 32;
	char **v = malloc((size_t)cap * sizeof *v);
	if (!v) {
		free(o);
		return 0;
	}
	for (char *rest = o, *ln; (ln = pkgdb_line(&rest));) {
		if (!*ln)
			continue;
		if (n == cap) {
			int nc = cap * 2;
			char **nv = realloc(v, (size_t)nc * sizeof *v);
			if (!nv)
				break;
			v = nv, cap = nc;
		}
		v[n] = strdup(ln);
		if (v[n])
			n++;
	}
	free(o);
	*out = v;
	return n;
}

void pkgdb_local_dir(char *out, size_t n)
{
	snprintf(out, n, "%s/var/lib/pacman/local", sysroot());
}

void pkgdb_pacman_cache_dir(char *out, size_t n)
{
	snprintf(out, n, "%s/var/cache/pacman/pkg", sysroot());
}

void pkgdb_yay_cache_dir(char *out, size_t n)
{
	config_cache_path(out, n, "yay");
}

static void updates_file(char *out, size_t n)
{
	config_cache_path(out, n, "deskpad/updates-check");
}

void pkgdb_updates_path(char *out, size_t n) { updates_file(out, n); }

#define AUR_MARK "\n== aur ==\n"

void pkgdb_updates_save(const char *repo, const char *aur)
{
	char path[PATH_MAX + 32];
	Saving s;
	updates_file(path, sizeof path);
	if (save_open(&s, path) != 0)
		return;
	fprintf(s.f, "%lld\n%s" AUR_MARK "%s", (long long)time(NULL), repo ? repo : "", aur ? aur : "");
	save_close(&s);
}

int pkgdb_updates_load(char **repo, char **aur, time_t *when)
{
	char path[PATH_MAX + 32];
	struct stat st, db;
	updates_file(path, sizeof path);
	FILE *f = fopen(path, "r");
	if (!f)
		return 0;
	char *text = NULL;
	long long at = 0;
	int ok = fstat(fileno(f), &st) == 0 && st.st_size > 0 && st.st_size < (4 << 20) &&
	         (text = malloc((size_t)st.st_size + 1)) && fread(text, 1, (size_t)st.st_size, f) == (size_t)st.st_size;
	fclose(f);
	char *nl = ok ? (text[st.st_size] = 0, strchr(text, '\n')) : NULL, *mark = nl ? strstr(nl, AUR_MARK) : NULL;
	time_t now = time(NULL);
	if (mark)
		at = atoll(text);
	/* (half an hour at most, and nothing installed or removed since: pacman's own record says) */
	if (!mark || at > now || now - at > 30 * 60 || (stat("/var/lib/pacman/local", &db) == 0 && db.st_mtime > at)) {
		free(text);
		return 0;
	}
	*mark = 0;
	*repo = strdup(nl + 1);
	*aur = strdup(mark + strlen(AUR_MARK));
	*when = (time_t)at;
	free(text);
	if (!*repo || !*aur) {
		free(*repo), free(*aur);
		return 0;
	}
	return 1;
}

enum { MAX_DEPTH = 64 };   /* (folders in folders: a program's source goes past twenty) */

static long long dir_size_rec(const char *dir, int depth)
{
	if (depth > MAX_DEPTH)
		return 0;
	DIR *d = opendir(dir);
	if (!d)
		return -1;
	long long total = 0;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (de->d_name[0] == '.' && (!de->d_name[1] || (de->d_name[1] == '.' && !de->d_name[2])))
			continue;
		char p[PATH_MAX];
		int k = snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
		if (k <= 0 || (size_t)k >= sizeof p)
			continue;
		struct stat st;
		if (lstat(p, &st) != 0)
			continue;
		if (S_ISDIR(st.st_mode)) {
			long long sub = dir_size_rec(p, depth + 1);
			if (sub > 0)
				total += sub;
		} else if (S_ISREG(st.st_mode))
			total += (long long)st.st_size;
	}
	closedir(d);
	return total;
}

long long pkgdb_dir_size(const char *dir)
{
	return dir_size_rec(dir, 0);
}

/* ---------- what cleaning pacman's cache frees ---------- */

/* one segment of a version against another, as pacman orders them (alpm's rpmvercmp): runs of digits by value,
 * runs of letters alphabetically, a number above letters, and what's left over below nothing but above letters */
static int ver_part_cmp(const char *one, const char *two)
{
	if (!strcmp(one, two))
		return 0;
	const char *p1 = one, *p2 = two;
	while (*one && *two) {
		while (*one && !isalnum((unsigned char)*one))
			one++;
		while (*two && !isalnum((unsigned char)*two))
			two++;
		if (!*one || !*two)
			break;
		if (one - p1 != two - p2)   /* (separators of different lengths: the shorter first) */
			return one - p1 < two - p2 ? -1 : 1;
		p1 = one, p2 = two;
		int num = isdigit((unsigned char)*p1) != 0;
		if (num) {
			while (isdigit((unsigned char)*p1))
				p1++;
			while (isdigit((unsigned char)*p2))
				p2++;
		} else {
			while (isalpha((unsigned char)*p1))
				p1++;
			while (isalpha((unsigned char)*p2))
				p2++;
		}
		if (p2 == two)   /* (a number against letters: the number's higher) */
			return num ? 1 : -1;
		if (num) {
			while (*one == '0' && one < p1)
				one++;
			while (*two == '0' && two < p2)
				two++;
			if (p1 - one != p2 - two)
				return p1 - one > p2 - two ? 1 : -1;
		}
		size_t l1 = (size_t)(p1 - one), l2 = (size_t)(p2 - two);
		int rc = memcmp(one, two, l1 < l2 ? l1 : l2);
		if (rc || l1 != l2)
			return rc ? (rc < 0 ? -1 : 1) : (l1 < l2 ? -1 : 1);
		one = p1, two = p2;
	}
	if (!*one && !*two)
		return 0;
	return (!*one && !isalpha((unsigned char)*two)) || isalpha((unsigned char)*one) ? -1 : 1;
}

/* epoch:version-release split, in place */
static void ver_split(char *evr, const char **e, const char **v, const char **r)
{
	char *s = evr;
	while (isdigit((unsigned char)*s))
		s++;
	char *dash = strrchr(s, '-');
	if (*s == ':') {
		*s++ = 0;
		*e = *evr ? evr : "0";
		*v = s;
	} else
		*e = "0", *v = evr;
	*r = NULL;
	if (dash)
		*dash = 0, *r = dash + 1;
}

int pkgdb_vercmp(const char *a, const char *b)
{
	if (!strcmp(a, b))
		return 0;
	char x[160], y[160];
	snprintf(x, sizeof x, "%s", a);
	snprintf(y, sizeof y, "%s", b);
	const char *e1, *v1, *r1, *e2, *v2, *r2;
	ver_split(x, &e1, &v1, &r1);
	ver_split(y, &e2, &v2, &r2);
	int c = ver_part_cmp(e1, e2);
	if (!c)
		c = ver_part_cmp(v1, v2);
	if (!c && r1 && r2)
		c = ver_part_cmp(r1, r2);
	return c;
}

typedef struct {
	char base[256];        /* "name-version-release-arch", then cut after the name: name, NUL, version-release */
	int ver;               /* (where the version starts in base, once cut) */
	long long bytes;       /* the package's file and its signature's */
} Cached;

static int base_order(const void *a, const void *b)
{
	return strcmp(((const Cached *)a)->base, ((const Cached *)b)->base);
}

static int cached_order(const void *a, const void *b)   /* by name, the newest of each first */
{
	const Cached *x = a, *y = b;
	int c = strcmp(x->base, y->base);
	return c ? c : -pkgdb_vercmp(x->base + x->ver, y->base + y->ver);
}

long long pkgdb_cache_freeable(const char *dir, const PkgList *installed, int keep)
{
	DIR *d = opendir(dir);
	if (!d)
		return 0;
	Cached *v = NULL;
	int n = 0, cap = 0;
	struct dirent *de;
	while ((de = readdir(d))) {
		const char *at = strstr(de->d_name, ".pkg.tar");
		size_t bl = at ? (size_t)(at - de->d_name) : 0, nl = strlen(de->d_name);
		if (nl > 5 && !strcmp(de->d_name + nl - 5, ".part"))
			continue;   /* (still coming down) */
		char p[PATH_MAX];
		struct stat st;
		int k = snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
		if (!bl || bl >= sizeof v->base || k <= 0 || (size_t)k >= sizeof p || lstat(p, &st) != 0 ||
		    !S_ISREG(st.st_mode))
			continue;
		if (n == cap) {
			Cached *nv = realloc(v, (size_t)(cap ? cap * 2 : 256) * sizeof *v);
			if (!nv)
				break;
			v = nv, cap = cap ? cap * 2 : 256;
		}
		memcpy(v[n].base, de->d_name, bl);
		v[n].base[bl] = 0;
		v[n].bytes = (long long)st.st_size;
		n++;
	}
	closedir(d);
	if (!n) {   /* (an empty cache: nothing to sort, and qsort mustn't be handed no array) */
		free(v);
		return 0;
	}
	/* a package and its signature: one, by the name before ".pkg.tar"; then name-version-release-arch parted at
	   its last three dashes (a name may have dashes of its own) */
	qsort(v, (size_t)n, sizeof *v, base_order);
	int m = 0;
	for (int i = 0; i < n; i++) {
		if (m && !strcmp(v[m - 1].base, v[i].base)) {
			v[m - 1].bytes += v[i].bytes;
			continue;
		}
		v[m++] = v[i];
	}
	int kept = 0;
	for (int i = 0; i < m; i++) {
		char *b = v[i].base, *arch = strrchr(b, '-'), *rel = NULL, *ver = NULL;
		if (arch)
			*arch = 0, rel = strrchr(b, '-');
		if (rel)
			*rel = 0, ver = strrchr(b, '-');
		if (!ver || ver == b)
			continue;   /* (not a package's name: left alone, as paccache leaves it) */
		*ver = 0, *rel = '-';
		v[kept] = v[i];
		v[kept++].ver = (int)(ver + 1 - b);
	}
	qsort(v, (size_t)kept, sizeof *v, cached_order);
	long long total = 0;
	for (int i = 0, nth = 0; i < kept; i++) {
		nth = i && !strcmp(v[i].base, v[i - 1].base) ? nth + 1 : 0;
		const Pkg *p = pkgs_find(installed, v[i].base);
		if (!p || (keep > 0 ? nth >= keep : strcmp(p->version, v[i].base + v[i].ver) != 0))
			total += v[i].bytes;
	}
	free(v);
	return total;
}

static int rm_rec(const char *path, int depth)
{
	if (depth > MAX_DEPTH)
		return -1;
	struct stat st;
	if (lstat(path, &st) != 0)
		return -1;
	if (!S_ISDIR(st.st_mode))
		return unlink(path);
	if ((st.st_mode & 0700) != 0700)   /* (Go keeps what it downloads in folders that can't be written in) */
		chmod(path, 0700);
	DIR *d = opendir(path);
	if (!d)
		return -1;
	int err = 0;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (de->d_name[0] == '.' && (!de->d_name[1] || (de->d_name[1] == '.' && !de->d_name[2])))
			continue;
		char p[PATH_MAX];
		int k = snprintf(p, sizeof p, "%s/%s", path, de->d_name);
		if (k <= 0 || (size_t)k >= sizeof p)
			continue;
		if (rm_rec(p, depth + 1) != 0)
			err = -1;
	}
	closedir(d);
	return rmdir(path) == 0 && !err ? 0 : -1;
}

int pkgdb_clean_yay_cache(void)
{
	char dir[PATH_MAX];
	pkgdb_yay_cache_dir(dir, sizeof dir);
	DIR *d = opendir(dir);
	if (!d)
		return errno == ENOENT ? 0 : -1;
	int err = 0;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (de->d_name[0] == '.' && (!de->d_name[1] || (de->d_name[1] == '.' && !de->d_name[2])))
			continue;
		/* (keep yay's own completion/vcs json files if any; clear package build folders and tarballs) */
		if (!strcmp(de->d_name, "completion.cache") || !strcmp(de->d_name, "vcs.json"))
			continue;
		char p[PATH_MAX];
		int k = snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
		if (k <= 0 || (size_t)k >= sizeof p)
			continue;
		if (rm_rec(p, 0) != 0)
			err = -1;
	}
	closedir(d);
	return err;
}
