/* The explorer's file side: listing, file types (the shared MIME database), the Trash (freedesktop
 * Trash spec), deleting, and copying or moving in the background. */
#define _GNU_SOURCE   /* (FNM_CASEFOLD; nftw) */
#include "explorer.h"
#include "config.h"
#include "util.h"
#include "i18n.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <ftw.h>
#include <locale.h>
#include <limits.h>
#include <mntent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <sys/wait.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>

/* ---- file types: /usr/share/mime (globs2 for names, generic-icons, <type>.xml for descriptions) ---- */

typedef struct { char *pattern; char *type; int weight, literal, cs, next, wild; } Glob;   /* cs: case matters; wild: fnmatch */
static Glob *globs;
static int nglobs;
static int mime_loaded;

/* the patterns indexed: "*.tar.gz" under "gz" (its last extension, lowercase), whole names under the
 * name; the few without a dot ("*~") in a list of their own (next: the chain, -1 at its end) */
#define GLOB_BUCKETS 2048
static int bucket[GLOB_BUCKETS], odd_first = -1;

static unsigned glob_hash(const char *s, size_t n)
{
	unsigned h = 2166136261u;
	for (size_t i = 0; i < n; i++)
		h = (h ^ (unsigned char)tolower((unsigned char)s[i])) * 16777619u;
	return h % GLOB_BUCKETS;
}

static void index_globs(void)
{
	for (int i = 0; i < GLOB_BUCKETS; i++)
		bucket[i] = -1;
	for (int i = nglobs - 1; i >= 0; i--) {   /* (backwards: each chain keeps the file's order) */
		Glob *g = &globs[i];
		const char *key = g->pattern;
		if (!g->literal) {
			const char *dot = strrchr(g->pattern, '.');
			if (!dot || g->wild) {
				g->next = odd_first;
				odd_first = i;
				continue;
			}
			key = dot + 1;
		}
		unsigned h = glob_hash(key, strlen(key));
		g->next = bucket[h];
		bucket[h] = i;
	}
}

typedef struct { char *type, *desc, *icon; int kind; } TypeInfo;
static TypeInfo *types;
static int ntypes, ctypes;

static void load_globs(void)
{
	mime_loaded = 1;
	FILE *f = fopen("/usr/share/mime/globs2", "r");
	if (!f)
		return;
	char line[512];
	int cap = 0;
	while (fgets(line, sizeof line, f)) {
		if (line[0] == '#')
			continue;
		line[strcspn(line, "\n")] = 0;
		char *w = strtok(line, ":"), *t = strtok(NULL, ":"), *p = strtok(NULL, ":"), *fl = strtok(NULL, ":");
		if (!w || !t || !p)
			continue;
		/* "*.ext" (by suffix), a whole name ("core"), or anything else ("[Mm]akefile", "README*": fnmatch) */
		int literal = !strpbrk(p, "*?["), wild = !literal && (p[0] != '*' || strpbrk(p + 1, "*?["));
		if (nglobs == cap) {
			cap = cap ? cap * 2 : 1024;
			Glob *ng = realloc(globs, (size_t)cap * sizeof *ng);
			if (!ng)
				break;
			globs = ng;
		}
		globs[nglobs++] = (Glob){strdup(literal || wild ? p : p + 1), strdup(t), atoi(w), literal, fl && strstr(fl, "cs") != NULL,
		                         -1, wild};
	}
	fclose(f);
	index_globs();
}

static const char *type_of_name(const char *name)
{
	if (!mime_loaded)
		load_globs();
	if (!nglobs)
		return NULL;
	const Glob *best = NULL;
	size_t nl = strlen(name), best_len = 0;
	int best_exact = 0;
	/* the candidates: the patterns under the whole name, under its last extension, and the odd ones */
	const char *dot = strrchr(name, '.');
	int chains[3] = {bucket[glob_hash(name, nl)], dot ? bucket[glob_hash(dot + 1, strlen(dot + 1))] : -1, odd_first};
	for (int c = 0; c < 3; c++)
		for (int i = chains[c]; i >= 0; i = globs[i].next) {
			const Glob *g = &globs[i];
			if (c == 0 && !g->literal)
				continue;   /* (a pattern whose extension hashed like this name: seen in its own chain) */
			size_t pl = strlen(g->pattern);
			int exact;
			if (g->wild) {
				if (fnmatch(g->pattern, name, FNM_CASEFOLD) != 0)
					continue;
				exact = fnmatch(g->pattern, name, 0) == 0;
			} else {
				/* (globs2 writes names lowercase unless case matters: "makefile" is "Makefile" too) */
				if (g->literal ? strcasecmp(name, g->pattern) != 0 : pl > nl || strcasecmp(name + nl - pl, g->pattern) != 0)
					continue;
				exact = !strcmp(name + nl - pl, g->pattern);
			}
			if (g->cs && !exact)
				continue;
			/* (the spec's order: the weight, then the longest pattern (".tar.gz" over ".gz"); then the one
			 * whose case matches: "x.c" is C, "x.C" is C++) */
			if (!best || g->weight > best->weight ||
			    (g->weight == best->weight && (pl > best_len || (pl == best_len && exact > best_exact)))) {
				best = g;
				best_len = pl;
				best_exact = exact;
			}
		}
	return best ? best->type : NULL;
}

static int kind_of(const char *type, const char *generic)
{
	if (!type)
		return K_FILE;
	if (!strncmp(type, "text/", 5))
		return K_TEXT;
	if (!strncmp(type, "image/", 6))
		return K_IMAGE;
	if (!strncmp(type, "audio/", 6))
		return K_AUDIO;
	if (!strncmp(type, "video/", 6))
		return K_VIDEO;
	if (generic && !strcmp(generic, "package-x-generic"))
		return K_ARCHIVE;
	if (generic && !strcmp(generic, "x-office-document"))
		return K_DOCUMENT;
	if (strstr(type, "executable") || strstr(type, "x-sharedlib") || !strcmp(type, "application/x-msdownload") ||
	    !strcmp(type, "application/x-dosexec"))
		return K_EXEC;   /* (Windows programs too: a program's window, until their own icon is read) */
	return K_FILE;
}

static char *generic_icon(const char *type)   /* /usr/share/mime/generic-icons: "type:icon" */
{
	FILE *f = fopen("/usr/share/mime/generic-icons", "r");
	if (!f)
		return NULL;
	char line[256], *found = NULL;
	size_t tl = strlen(type);
	while (!found && fgets(line, sizeof line, f))
		if (!strncmp(line, type, tl) && line[tl] == ':') {
			line[strcspn(line, "\n")] = 0;
			found = strdup(line + tl + 1);
		}
	fclose(f);
	return found;
}

static const TypeInfo *type_info(const char *type)
{
	for (int i = 0; i < ntypes; i++)
		if (!strcmp(types[i].type, type))
			return &types[i];
	if (ntypes == ctypes) {
		int c = ctypes ? ctypes * 2 : 64;
		TypeInfo *nt = realloc(types, (size_t)c * sizeof *nt);
		if (!nt)
			return NULL;
		types = nt;
		ctypes = c;
	}
	TypeInfo *t = &types[ntypes++];
	t->type = strdup(type);
	const char *c = mime_comment(type);   /* (in the user's language: shared with the Control Panel's File Types) */
	t->desc = c ? strdup(c) : NULL;
	char *gen = generic_icon(type);
	/* the icon: "text/plain" -> "text-plain"; the theme falls back on the generic one where it's missing */
	char icon[160];
	snprintf(icon, sizeof icon, "%s", type);
	for (char *p = icon; *p; p++)
		if (*p == '/')
			*p = '-';
	t->icon = strdup(icon);
	t->kind = kind_of(type, gen);
	free(gen);
	return t;
}

/* a string kept for good (the entries point at their descriptions: one copy of each) */
static const char *intern(const char *str)
{
	static char **pool;
	static int npool, cpool;
	for (int i = 0; i < npool; i++)
		if (!strcmp(pool[i], str))
			return pool[i];
	if (npool == cpool) {
		int c = cpool ? cpool * 2 : 32;
		char **np = realloc(pool, (size_t)c * sizeof *np);
		if (!np)
			return _("File");
		pool = np;
		cpool = c;
	}
	char *copy = strdup(str);
	if (!copy)
		return _("File");
	return pool[npool++] = copy;
}

void fs_describe(const char *path, int is_dir, Entry *e)
{
	if (is_dir) {
		e->type = "inode/directory";
		e->desc = _("File Folder");
		e->icon = "folder";
		e->kind = K_FOLDER;
		return;
	}
	const char *base = strrchr(path, '/');
	base = base ? base + 1 : path;
	const char *type = type_of_name(base);
	const TypeInfo *t = type ? type_info(type) : NULL;
	e->type = type ? type : "application/octet-stream";
	e->icon = t ? t->icon : "text-x-generic";
	e->kind = t ? t->kind : K_FILE;
	if (t && t->desc)
		e->desc = t->desc;
	else {   /* (nothing known: "TXT File", as Windows named unknown types) */
		const char *dot = strrchr(base, '.');
		char d[64];
		if (dot && dot != base && strlen(dot + 1) < 12) {
			char ext[12];
			snprintf(ext, sizeof ext, "%s", dot + 1);
			for (char *p = ext; *p; p++)
				*p = (char)toupper((unsigned char)*p);
			snprintf(d, sizeof d, _("%s File"), ext);
		} else
			snprintf(d, sizeof d, "%s", _("File"));
		e->desc = intern(d);
	}
	struct stat st;   /* (a program without a known type: an application) */
	if ((!type || !strcmp(type, "application/octet-stream")) && stat(path, &st) == 0 && (st.st_mode & S_IXUSR) &&
	    S_ISREG(st.st_mode)) {
		e->kind = K_EXEC;
		e->icon = "application-x-executable";
		e->desc = _("Application");
	}
}

/* ---- listing ---- */

int fs_list(const char *dir, int hidden, Entry **out)
{
	DIR *d = opendir(dir);
	if (!d)
		return -1;
	int n = 0, cap = 64;
	Entry *e = malloc((size_t)cap * sizeof *e);
	if (!e) {
		closedir(d);
		errno = ENOMEM;
		return -1;
	}
	struct dirent *de;
	while ((de = readdir(d))) {
		const char *nm = de->d_name;
		if (!strcmp(nm, ".") || !strcmp(nm, ".."))
			continue;
		if (nm[0] == '.' && !hidden)
			continue;
		char path[4096];
		snprintf(path, sizeof path, "%s/%s", dir, nm);
		struct stat st, lst;
		if (lstat(path, &lst) != 0)
			continue;
		int is_link = S_ISLNK(lst.st_mode);
		if (stat(path, &st) != 0)
			st = lst;   /* (a broken link: what it is itself) */
		if (n == cap) {
			cap *= 2;
			Entry *ne = realloc(e, (size_t)cap * sizeof *ne);
			if (!ne)
				break;
			e = ne;
		}
		Entry *x = &e[n++];
		memset(x, 0, sizeof *x);
		x->name = strdup(nm);
		if (!x->name) {
			n--;
			continue;
		}
		x->dir = S_ISDIR(st.st_mode);
		x->link = is_link;
		x->hidden = nm[0] == '.';
		x->size = x->dir ? 0 : st.st_size;
		x->mtime = st.st_mtime;
		fs_describe(path, x->dir, x);
	}
	closedir(d);
	*out = e;
	return n;
}

void fs_free(Entry *e, int n)
{
	for (int i = 0; i < n; i++) {
		free(e[i].name);
		free(e[i].path);
	}
	free(e);
}

static int sort_by, sort_desc;

static int cmp_entries(const void *pa, const void *pb)
{
	const Entry *a = pa, *b = pb;
	if (a->dir != b->dir)   /* (folders first, whichever way it's sorted) */
		return b->dir - a->dir;
	int c = 0;
	switch (sort_by) {
	case SORT_SIZE:
		c = a->size < b->size ? -1 : a->size > b->size;
		break;
	case SORT_TYPE:
		c = i18n_collate(a->desc, b->desc);
		break;
	case SORT_DATE:
		c = a->mtime < b->mtime ? -1 : a->mtime > b->mtime;
		break;
	}
	if (!c)
		c = i18n_natural(a->name, b->name);   /* (as people read them: "file2" before "file10") */
	return sort_desc ? -c : c;
}

void fs_sort(Entry *e, int n, int by, int desc)
{
	sort_by = by;
	sort_desc = desc;
	qsort(e, (size_t)n, sizeof *e, cmp_entries);
}

void fs_size_text(off_t size, char *out, size_t n)
{
	/* Windows' way: whole kilobytes, rounded up, thousands grouped by the locale */
	long long kb = (size + 1023) / 1024;
	char digits[32], grouped[48];
	snprintf(digits, sizeof digits, "%lld", kb);
	const char *sep = i18n_thousands();
	size_t len = strlen(digits), o = 0;
	for (size_t i = 0; i < len && o + 4 < sizeof grouped; i++) {
		if (i && (len - i) % 3 == 0)
			o += (size_t)snprintf(grouped + o, sizeof grouped - o, "%s", sep);
		grouped[o++] = digits[i];
	}
	grouped[o] = 0;
	snprintf(out, n, "%s KB", grouped);
}

/* ---- names ---- */

static int taken(const char *path)   /* (by a link that leads nowhere too) */
{
	struct stat st;
	return lstat(path, &st) == 0;
}

void fs_unique(const char *dir, const char *name, int copy, char *out, size_t n)
{
	char path[4096];
	snprintf(out, n, "%s", name);
	snprintf(path, sizeof path, "%s/%s", dir, out);
	if (!taken(path))
		return;
	/* "Copy of x", "Copy (2) of x" for copies; "x (2)" for new things ("x (2).txt": before the extension) */
	int stem = fs_stem(name);
	for (int k = 1; k < 1000; k++) {
		if (!copy)
			snprintf(out, n, "%.*s (%d)%s", stem, name, k + 1, name + stem);
		else if (k == 1)
			snprintf(out, n, _("Copy of %s"), name);
		else
			snprintf(out, n, _("Copy (%d) of %s"), k, name);
		snprintf(path, sizeof path, "%s/%s", dir, out);
		if (!taken(path))
			return;
	}
}

/* "x (1).txt", "x (2).txt"...: the first not in dir (a file kept beside one of its name) */
void fs_numbered(const char *dir, const char *name, char *out, size_t n)
{
	int stem = fs_stem(name);
	char path[4096];
	for (int k = 1; k < 10000; k++) {
		snprintf(out, n, "%.*s (%d)%s", stem, name, k, name + stem);
		snprintf(path, sizeof path, "%s/%s", dir, out);
		if (!taken(path))
			return;
	}
}

/* a new file in dir: empty, or a copy of a template (File > New). Its name (made unique) in out; -1 errno */
int fs_new_file(const char *dir, const char *name, const char *tmpl, char *out, size_t n)
{
	char path[4096];
	int in = -1, fd = -1;
	struct stat st = {.st_mode = 0644};
	if (tmpl && ((in = open(tmpl, O_RDONLY | O_CLOEXEC)) < 0 || fstat(in, &st) != 0 || !S_ISREG(st.st_mode))) {
		int e = in < 0 ? errno : EINVAL;
		if (in >= 0)
			close(in);
		errno = e;
		return -1;
	}
	for (int tries = 0; tries < 5 && fd < 0; tries++) {   /* (someone else may take the name meanwhile) */
		fs_unique(dir, name, 0, out, n);
		if (snprintf(path, sizeof path, "%s/%s", dir, out) >= (int)sizeof path) {
			errno = ENAMETOOLONG;
			break;
		}
		fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, (st.st_mode & 0777) | 0600);
		if (fd < 0 && errno != EEXIST)
			break;
	}
	int ok = fd >= 0;
	char buf[65536];
	ssize_t r;
	while (ok && in >= 0 && (r = read(in, buf, sizeof buf)) != 0) {
		if (r < 0) {
			ok = errno == EINTR;
			continue;
		}
		for (ssize_t done = 0; ok && done < r;) {
			ssize_t w = write(fd, buf + done, (size_t)(r - done));
			if (w < 0 && errno != EINTR)
				ok = 0;
			else if (w > 0)
				done += w;
		}
	}
	int e = errno;
	if (fd >= 0 && close(fd) != 0 && ok)
		ok = 0, e = errno;
	if (in >= 0)
		close(in);
	if (!ok && fd >= 0)
		unlink(path);   /* (half a copy isn't left behind) */
	errno = e;
	return ok ? 0 : -1;
}

/* ---- the Trash: ~/.local/share/Trash/{files,info} ---- */

static void url_escape(const char *in, char *out, size_t n)   /* (the .trashinfo Path= is %-escaped) */
{
	size_t o = 0;
	for (; *in && o + 4 < n; in++) {
		unsigned char c = (unsigned char)*in;
		if (isalnum(c) || strchr("/-_.~", c))
			out[o++] = (char)c;
		else
			o += (size_t)snprintf(out + o, n - o, "%%%02X", c);
	}
	out[o] = 0;
}

/* the top of the file system a path is on (its mount point): up from it while the device stays the same */
static int topdir_of(const char *path, char *out, size_t n, dev_t dev)
{
	char p[4096];
	if (!realpath(path, p))
		return -1;
	for (;;) {
		char *slash = strrchr(p, '/');
		if (!slash || slash == p) {   /* (up to the root) */
			struct stat st;
			if (stat("/", &st) == 0 && st.st_dev == dev)
				snprintf(p, sizeof p, "/");
			break;
		}
		*slash = 0;
		struct stat st;
		if (stat(p, &st) != 0 || st.st_dev != dev) {
			*slash = '/';
			break;
		}
	}
	snprintf(out, n, "%s", p);
	return 0;
}

/* A disk's Trash may be root's to begin with (a FAT or NTFS disk mounted without our uid: everything on it is),
 * and then others may be able to write in it too. Its files and info folders have to be folders: a link put in
 * their place would send what's thrown away somewhere else, and have Empty Recycle Bin empty that place. */
static int trash_linked(const char *trash)
{
	static const char *const sub[] = {"files", "info"};
	for (int i = 0; i < 2; i++) {
		char p[4300];
		struct stat st;
		snprintf(p, sizeof p, "%s/%s", trash, sub[i]);
		if (lstat(p, &st) == 0 && !S_ISDIR(st.st_mode))
			return 1;
	}
	return 0;
}

/* the Trash for a file on another disk (the spec's): $topdir/.Trash/$uid if the administrator made
 * $topdir/.Trash (sticky, not a link), else $topdir/.Trash-$uid; 0 and its folder in out */
static int disk_trash(const char *path, dev_t dev, char *out, size_t n, char *top, size_t tn)
{
	char parent[4096];
	snprintf(parent, sizeof parent, "%s", path);
	char *slash = strrchr(parent, '/');
	if (slash)
		*(slash == parent ? slash + 1 : slash) = 0;
	if (topdir_of(slash ? parent : ".", top, tn, dev) != 0)
		return -1;
	const char *t = strcmp(top, "/") ? top : "";
	char shared[4200];
	struct stat st;
	snprintf(shared, sizeof shared, "%s/.Trash", t);
	if (lstat(shared, &st) == 0 && S_ISDIR(st.st_mode) && (st.st_mode & S_ISVTX)) {
		int k = snprintf(out, n, "%s/.Trash/%u", t, (unsigned)getuid());
		if (k > 0 && (size_t)k < n && (mkdir(out, 0700) == 0 || errno == EEXIST) &&
		    lstat(out, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == getuid() && !trash_linked(out))
			return 0;
	}
	int k = snprintf(out, n, "%s/.Trash-%u", t, (unsigned)getuid());
	if (k < 0 || (size_t)k >= n)
		return -1;
	if (mkdir(out, 0700) != 0 && errno != EEXIST)
		return -1;
	if (lstat(out, &st) != 0 || !S_ISDIR(st.st_mode) ||
	    (st.st_uid != getuid() && !(st.st_uid == 0 && access(out, R_OK | W_OK | X_OK) == 0)) || trash_linked(out))
		return -1;   /* (someone else's, or a link: not to be trusted) */
	return 0;
}

static char last_trashed[5400];

const char *fs_last_trashed(void)
{
	return last_trashed;
}

/* gvfs's own mounts (a phone or camera through gvfs-mtp or gphoto2, under /run/user/N/gvfs): reached through FUSE,
   which can't be written through the way a disk is (a file made then written to piece by piece isn't what MTP
   does), and with no Trash of their own; gio talks to gvfs directly instead */
static int on_gvfs(const char *path)
{
	struct statfs sf;
	return strstr(path, "/gvfs/") && statfs(path, &sf) == 0 && sf.f_type == 0x65735546;   /* (FUSE's) */
}

static int on_gvfs_dir(const char *path)   /* (what's to be made there: its folder's) */
{
	char dir[4096];
	const char *slash = strrchr(path, '/');
	if (!slash || slash == path)
		return 0;
	snprintf(dir, sizeof dir, "%.*s", (int)(slash - path), path);
	return on_gvfs(dir);
}

int fs_no_trash(const char *path)
{
	/* (gvfs's, and the phones mounted with aft-mtp-mount, jmtpfs or simple-mtpfs under deskpad-mtp: see mtp.c) */
	struct statfs sf;
	return on_gvfs(path) || ((strstr(path, "/deskpad-mtp/") || strstr(path, "/deskpad-mtp-")) && statfs(path, &sf) == 0 &&
	                         sf.f_type == 0x65735546);
}

int fs_trash(const char *path)
{
	if (fs_no_trash(path)) {   /* (nowhere to keep it: deleted for good only, after asking) */
		errno = EXDEV;
		return -1;
	}
	const char *dh = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
	char trash[4096], files[4200], info[4200], top[4096] = "";
	if (dh && *dh)
		snprintf(trash, sizeof trash, "%s/Trash", dh);
	else
		snprintf(trash, sizeof trash, "%s/.local/share/Trash", home ? home : "");
	/* (a file on another disk goes to that disk's own Trash: moving it home would be a copy) */
	struct stat fst, hst;
	if (lstat(path, &fst) != 0)
		return -1;
	if (config_make_dirs(trash, 0700, 0700) == 0 && stat(trash, &hst) == 0 && hst.st_dev != fst.st_dev &&
	    disk_trash(path, fst.st_dev, trash, sizeof trash, top, sizeof top) != 0) {
		errno = EXDEV;
		return -1;
	}
	snprintf(files, sizeof files, "%s/files", trash);
	snprintf(info, sizeof info, "%s/info", trash);
	if (config_make_dirs(files, 0700, 0700) || config_make_dirs(info, 0700, 0700))
		return -1;
	const char *base = strrchr(path, '/');
	base = base ? base + 1 : path;
	char abs[4096], esc[12288], date[32], pdir[4096], rdir[4096];
	snprintf(pdir, sizeof pdir, "%.*s", (int)(base - path), path);
	if (!*pdir)
		snprintf(pdir, sizeof pdir, ".");
	struct stat pst;
	if (stat(pdir, &pst) == 0 && stat(files, &hst) == 0 && pst.st_dev == hst.st_dev && pst.st_ino == hst.st_ino) {
		snprintf(last_trashed, sizeof last_trashed, "%s", path);
		return 0;   /* (it's there already, with its record) */
	}
	/* a free name in both folders: the .trashinfo is made first, exclusively, to claim it */
	char name[1024], ipath[5400], fpath[5400];
	int fd = -1, bl = (int)strlen(base);
	if (bl > NAME_MAX - 15)   /* (room for ".9999" and ".trashinfo": its own name is in the record. Whole characters) */
		for (bl = NAME_MAX - 15; bl > 1 && ((unsigned char)base[bl] & 0xc0) == 0x80;)
			bl--;
	for (int k = 1; k < 10000 && fd < 0; k++) {
		if (k == 1)
			snprintf(name, sizeof name, "%.*s", bl, base);
		else
			snprintf(name, sizeof name, "%.*s.%d", bl, base, k);
		snprintf(ipath, sizeof ipath, "%s/%s.trashinfo", info, name);
		snprintf(fpath, sizeof fpath, "%s/%s", files, name);
		if (taken(fpath))
			continue;
		fd = open(ipath, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
		if (fd < 0 && errno != EEXIST)
			return -1;
	}
	if (fd < 0)
		return -1;
	/* its own absolute path: the folder it's in resolved, then its name (a link is the link, not where it
	 * points) */
	if (!realpath(pdir, rdir) || snprintf(abs, sizeof abs, "%s/%s", strcmp(rdir, "/") ? rdir : "", base) >= (int)sizeof abs) {
		close(fd);
		unlink(ipath);
		return -1;
	}
	/* (in a disk's own Trash, the path is from the top of that disk) */
	const char *rel = abs;
	size_t tl = strlen(top);
	if (*top && strcmp(top, "/") && !strncmp(abs, top, tl) && abs[tl] == '/')
		rel = abs + tl + 1;
	url_escape(rel, esc, sizeof esc);
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	strftime(date, sizeof date, "%Y-%m-%dT%H:%M:%S", &tm);
	int written = dprintf(fd, "[Trash Info]\nPath=%s\nDeletionDate=%s\n", esc, date) >= 0, err = errno;
	if (close(fd) != 0 && written)
		written = 0, err = errno;
	if (!written) {
		unlink(ipath);
		errno = err;
		return -1;
	}
	if (rename(path, fpath) != 0) {
		int err = errno;
		unlink(ipath);
		errno = err;   /* (the caller offers deleting for good) */
		return -1;
	}
	snprintf(last_trashed, sizeof last_trashed, "%s", fpath);
	return 0;
}

/* ---- the Trash's own side: what's in it, putting things back, emptying it ---- */

void fs_trash_dir(char *out, size_t n)   /* the home Trash (its files/ and info/ are in it) */
{
	const char *dh = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
	char t[4096];
	if (dh && *dh)
		snprintf(t, sizeof t, "%s/Trash", dh);
	else
		snprintf(t, sizeof t, "%s/.local/share/Trash", home ? home : "");
	char real[PATH_MAX];   /* (as the explorer's paths are: links resolved; or as it is, if it isn't made yet) */
	snprintf(out, n, "%s", realpath(t, real) ? real : t);
}

void fs_trash_files(char *out, size_t n)
{
	char t[4096];
	fs_trash_dir(t, sizeof t);
	snprintf(out, n, "%s/files", t);
}

int fs_is_trash(const char *path)
{
	char files[4200];
	fs_trash_files(files, sizeof files);
	return !strcmp(path, files);
}

/* the home Trash made, if it isn't there yet (nothing has been deleted at home): a place to show, so the other
   disks' deleted files can be seen */
void fs_trash_make(void)
{
	char t[4096], d[4200];
	fs_trash_dir(t, sizeof t);
	snprintf(d, sizeof d, "%.4095s/files", t);
	config_make_dirs(d, 0700, 0700);
	snprintf(d, sizeof d, "%.4095s/info", t);
	config_make_dirs(d, 0700, 0700);
}

/* where a trashed file (its path in Trash/files) came from, and when it was deleted (as text); 0 ok */
static int read_trash_info(const char *trashed, char *orig, size_t on, char *when, size_t wn)
{
	const char *base = strrchr(trashed, '/');
	if (!base)
		return -1;
	char dir[4096], info[4400];
	snprintf(dir, sizeof dir, "%.*s", (int)(base - trashed), trashed);   /* .../Trash/files */
	char *files = strrchr(dir, '/');
	if (!files || strcmp(files, "/files"))
		return -1;
	*files = 0;
	snprintf(info, sizeof info, "%s/info/%s.trashinfo", dir, base + 1);
	FILE *f = fopen(info, "r");
	if (!f)
		return -1;
	char line[12400];   /* (its path %-escaped, three bytes for one) */
	int got = 0;
	if (wn)
		*when = 0;
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (!strncmp(line, "Path=", 5)) {
			char p[4096], *o = p;
			for (const char *c = line + 5; *c && o < p + sizeof p - 1; c++) {
				unsigned v;
				if (*c == '%' && c[1] && c[2] && sscanf(c + 1, "%2x", &v) == 1) {
					*o++ = (char)v;
					c += 2;
				} else
					*o++ = *c;
			}
			*o = 0;
			if (p[0] == '/')
				snprintf(orig, on, "%s", p);
			else {   /* (a disk's own Trash: the path is from the top of that disk, where its .Trash is) */
				char top[4096];
				snprintf(top, sizeof top, "%s", dir);
				char *sl = strrchr(top, '/');   /* (.../top/.Trash-1000, or .../top/.Trash/1000) */
				if (sl)
					*sl = 0;
				char *t2 = strrchr(top, '/');
				if (t2 && !strcmp(t2 + 1, ".Trash"))
					*t2 = 0;
				if ((size_t)snprintf(orig, on, "%s/%s", top, p) >= on)
					break;   /* (cut short, it'd be another place) */
			}
			got = 1;
		} else if (!strncmp(line, "DeletionDate=", 13) && wn) {
			struct tm tm = {0};
			if (strptime(line + 13, "%Y-%m-%dT%H:%M:%S", &tm)) {
				tm.tm_isdst = -1;
				i18n_when(mktime(&tm), when, wn);
			}
		}
	}
	fclose(f);
	return got ? 0 : -1;
}

/* (the Trash view asks for every item on every refresh: the records are kept, read again only when one's
 * file changes, and dropped when the item leaves the Trash) */
#define TI_BUCKETS 512
typedef struct TrashInfo {
	struct TrashInfo *next;
	time_t mtime;
	long mtime_ns;
	char *orig;          /* (allocated with the record, after its name) */
	char when[64];
	char trashed[];
} TrashInfo;
static TrashInfo *ti_bucket[TI_BUCKETS];

static unsigned ti_hash(const char *s)
{
	unsigned h = 2166136261u;
	while (*s)
		h = (h ^ (unsigned char)*s++) * 16777619u;
	return h % TI_BUCKETS;
}

static void ti_drop(const char *trashed)
{
	for (TrashInfo **pp = &ti_bucket[ti_hash(trashed)]; *pp; pp = &(*pp)->next)
		if (!strcmp((*pp)->trashed, trashed)) {
			TrashInfo *t = *pp;
			*pp = t->next;
			free(t);
			return;
		}
}

static void ti_clear(void)
{
	for (int i = 0; i < TI_BUCKETS; i++)
		while (ti_bucket[i]) {
			TrashInfo *t = ti_bucket[i];
			ti_bucket[i] = t->next;
			free(t);
		}
}

static void info_path(const char *trashed, char *out, size_t n);

int fs_trash_info(const char *trashed, char *orig, size_t on, char *when, size_t wn)
{
	char info[4400];
	struct stat st;
	info_path(trashed, info, sizeof info);
	if (stat(info, &st) != 0) {
		ti_drop(trashed);
		return -1;
	}
	unsigned h = ti_hash(trashed);
	TrashInfo *t = ti_bucket[h];
	while (t && strcmp(t->trashed, trashed))
		t = t->next;
	if (!t || t->mtime != st.st_mtim.tv_sec || t->mtime_ns != st.st_mtim.tv_nsec) {
		char o[4096], w[64] = "";
		if (read_trash_info(trashed, o, sizeof o, w, sizeof w) != 0)
			return -1;
		if (t)
			ti_drop(trashed);   /* (changed: made again, as its new path may be longer) */
		size_t tl = strlen(trashed) + 1, ol = strlen(o) + 1;
		if (!(t = malloc(sizeof *t + tl + ol))) {   /* (no memory to keep it: the answer, still) */
			snprintf(orig, on, "%s", o);
			if (wn)
				snprintf(when, wn, "%s", w);
			return 0;
		}
		memcpy(t->trashed, trashed, tl);
		t->orig = t->trashed + tl;
		memcpy(t->orig, o, ol);
		snprintf(t->when, sizeof t->when, "%s", w);
		t->mtime = st.st_mtim.tv_sec;
		t->mtime_ns = st.st_mtim.tv_nsec;
		t->next = ti_bucket[h];
		ti_bucket[h] = t;
	}
	snprintf(orig, on, "%s", t->orig);
	if (wn)
		snprintf(when, wn, "%s", t->when);
	return 0;
}

static void info_path(const char *trashed, char *out, size_t n)
{
	const char *base = strrchr(trashed, '/');
	char dir[4096];
	snprintf(dir, sizeof dir, "%.*s", base ? (int)(base - trashed) : 0, trashed);
	char *files = strrchr(dir, '/');
	if (files)
		*files = 0;
	snprintf(out, n, "%s/info/%s.trashinfo", dir, base ? base + 1 : trashed);
}

/* back where it came from (its folders made again if they've gone); -1 with errno (EEXIST: something's
 * there now) */
int fs_restore(const char *trashed)
{
	char orig[4096];
	if (fs_trash_info(trashed, orig, sizeof orig, NULL, 0) != 0) {
		errno = ENOENT;
		return -1;
	}
	config_make_dirs_for(orig, 0755);   /* (its folder may have gone meanwhile) */
	if (fs_rename(trashed, orig) != 0)
		return -1;
	char info[4400];
	info_path(trashed, info, sizeof info);
	unlink(info);
	ti_drop(trashed);
	return 0;
}

/* deleted for good from the Trash: the file and its record */
int fs_trash_forget(const char *trashed)
{
	char info[4400];
	info_path(trashed, info, sizeof info);
	int r = fs_delete(trashed);
	if (r == 0 || errno == ENOENT) {
		unlink(info);
		ti_drop(trashed);
	}
	return r;
}

/* collect home Trash + every mounted external volume's Trash (.Trash/<uid> and .Trash-<uid>), deduplicated */
/* local: not the network's (NFS, Samba, SSH...): for what's asked every few seconds (the Trash's icon), which a
   share that stopped answering would otherwise hang each time */
static int all_trash_dirs(char out[][4096], int max, int local)
{
	int n = 0;
	dev_t seen_dev[64];
	ino_t seen_ino[64];
	int nseen = 0;
	if (max <= 0)
		return 0;
	fs_trash_dir(out[0], 4096);
	struct stat hst;
	if (stat(out[0], &hst) == 0 && S_ISDIR(hst.st_mode)) {
		seen_dev[nseen] = hst.st_dev;
		seen_ino[nseen] = hst.st_ino;
		nseen++;
	}
	n = 1;
	FILE *mt = setmntent("/proc/mounts", "r");
	if (!mt)
		return n;
	uid_t uid = getuid();
	struct mntent *me;
	while (n < max && (me = getmntent(mt))) {
		const char *ty = me->mnt_type, *dir = me->mnt_dir;
		if (!ty || !dir || dir[0] != '/')
			continue;
		if (!strcmp(ty, "proc") || !strcmp(ty, "sysfs") || !strcmp(ty, "devtmpfs") || !strcmp(ty, "devpts") ||
		    !strcmp(ty, "cgroup") || !strcmp(ty, "cgroup2") || !strcmp(ty, "pstore") ||
		    !strcmp(ty, "efivarfs") || !strcmp(ty, "bpf") || !strcmp(ty, "tracefs") || !strcmp(ty, "debugfs") ||
		    !strcmp(ty, "securityfs") || !strcmp(ty, "hugetlbfs") || !strcmp(ty, "mqueue") || !strcmp(ty, "autofs") ||
		    !strcmp(ty, "configfs") || !strcmp(ty, "fusectl") || !strcmp(ty, "nsfs") ||
		    !strcmp(ty, "rpc_pipefs") || !strcmp(ty, "squashfs") ||
		    !strcmp(ty, "fuse.portal") || !strcmp(ty, "fuse.gvfsd-fuse"))
			continue;   /* (not tmpfs or overlay: files are kept there, and go to a Trash of its own as a disk's do) */
		if (local && (!strncmp(ty, "nfs", 3) || !strcmp(ty, "cifs") || !strncmp(ty, "smb", 3) || !strcmp(ty, "9p") ||
		              !strcmp(ty, "ceph") || !strcmp(ty, "afs") || !strcmp(ty, "davfs") || !strcmp(ty, "ncpfs") ||
		              !strcmp(ty, "fuse.sshfs") || !strcmp(ty, "fuse.davfs2") || !strcmp(ty, "fuse.curlftpfs") ||
		              !strcmp(ty, "fuse.rclone")))
			continue;
		const char *t = strcmp(dir, "/") ? dir : "";
		char cands[2][4096];
		int nc = 0;
		struct stat st;
		char shared[4200];
		snprintf(shared, sizeof shared, "%s/.Trash", t);
		if (lstat(shared, &st) == 0 && S_ISDIR(st.st_mode) && (st.st_mode & S_ISVTX)) {
			if (snprintf(cands[nc], sizeof cands[0], "%s/.Trash/%u", t, (unsigned)uid) < (int)sizeof cands[0])
				nc++;
		}
		if (snprintf(cands[nc], sizeof cands[0], "%s/.Trash-%u", t, (unsigned)uid) < (int)sizeof cands[0])
			nc++;
		for (int c = 0; c < nc && n < max; c++) {
			if (lstat(cands[c], &st) != 0 || !S_ISDIR(st.st_mode))
				continue;
			if ((st.st_uid != uid && !(st.st_uid == 0 && access(cands[c], R_OK | X_OK) == 0)) || trash_linked(cands[c]))
				continue;
			int dup = 0;
			for (int j = 0; j < nseen; j++)
				if (seen_dev[j] == st.st_dev && seen_ino[j] == st.st_ino) {
					dup = 1;
					break;
				}
			if (dup)
				continue;
			if (nseen < 64) {
				seen_dev[nseen] = st.st_dev;
				seen_ino[nseen] = st.st_ino;
				nseen++;
			}
			snprintf(out[n++], 4096, "%s", cands[c]);
		}
	}
	endmntent(mt);
	return n;
}

int fs_trash_has_files(void)
{
	char dirs[32][4096];
	int nd = all_trash_dirs(dirs, 32, 1);
	for (int i = 0; i < nd; i++) {
		char fdir[4200];
		snprintf(fdir, sizeof fdir, "%.4095s/files", dirs[i]);
		DIR *d = opendir(fdir);
		if (!d)
			continue;
		struct dirent *de;
		while ((de = readdir(d))) {
			if (strcmp(de->d_name, ".") && strcmp(de->d_name, "..")) {
				closedir(d);
				return 1;
			}
		}
		closedir(d);
	}
	return 0;
}

int fs_trash_list(Entry **out)
{
	char dirs[32][4096];
	int nd = all_trash_dirs(dirs, 32, 0);
	int n = 0, cap = 64;
	Entry *e = malloc((size_t)cap * sizeof *e);
	if (!e) {
		errno = ENOMEM;
		return -1;
	}
	for (int i = 0; i < nd; i++) {
		char fdir[4200];
		snprintf(fdir, sizeof fdir, "%.4095s/files", dirs[i]);
		DIR *d = opendir(fdir);
		if (!d)
			continue;
		struct dirent *de;
		while ((de = readdir(d))) {
			const char *nm = de->d_name;
			if (!strcmp(nm, ".") || !strcmp(nm, ".."))
				continue;
			char path[4500];
			if (snprintf(path, sizeof path, "%s/%s", fdir, nm) >= (int)sizeof path)
				continue;
			struct stat st, lst;
			if (lstat(path, &lst) != 0)
				continue;
			int is_link = S_ISLNK(lst.st_mode);
			if (stat(path, &st) != 0)
				st = lst;
			if (n == cap) {
				cap *= 2;
				Entry *ne = realloc(e, (size_t)cap * sizeof *ne);
				if (!ne)
					break;
				e = ne;
			}
			Entry *x = &e[n++];
			memset(x, 0, sizeof *x);
			x->name = strdup(nm);
			x->path = strdup(path);
			if (!x->name || !x->path) {
				free(x->name);
				free(x->path);
				n--;
				continue;
			}
			x->dir = S_ISDIR(st.st_mode);
			x->link = is_link;
			x->hidden = nm[0] == '.';
			x->size = x->dir ? 0 : st.st_size;
			x->mtime = lst.st_mtime;
			fs_describe(path, x->dir, x);
		}
		closedir(d);
	}
	*out = e;
	return n;
}

int fs_empty_trash(void)
{
	char dirs[32][4096], d[4200];
	int nd = all_trash_dirs(dirs, 32, 0);
	int failed = 0;
	static const char *const sub[] = {"files", "info", "expunged"};
	for (int i = 0; i < nd; i++) {
		for (int k = 0; k < 3; k++) {
			snprintf(d, sizeof d, "%.4095s/%s", dirs[i], sub[k]);
			DIR *dd = opendir(d);
			struct dirent *de;
			while (dd && (de = readdir(dd))) {
				if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
					continue;
				char p[4500];
				size_t l = strlen(de->d_name);
				if (k == 1 && l > 10) {   /* (its record: "name.trashinfo") */
					snprintf(p, sizeof p, "%.4095s/files/%.*s", dirs[i], (int)l - 10, de->d_name);
					if (taken(p))
						continue;
				}
				snprintf(p, sizeof p, "%s/%s", d, de->d_name);
				failed |= fs_delete(p) != 0;
			}
			if (dd)
				closedir(dd);
		}
		snprintf(d, sizeof d, "%.4095s/directorysizes", dirs[i]);
		unlink(d);
	}
	ti_clear();
	return failed ? -1 : 0;
}

static int remove_one(const char *p, const struct stat *st, int flag, struct FTW *f)
{
	(void)st, (void)flag, (void)f;
	return remove(p);
}

int fs_delete(const char *path)
{
	struct stat st;
	if (lstat(path, &st) != 0)
		return -1;
	if (!S_ISDIR(st.st_mode))
		return unlink(path);
	return nftw(path, remove_one, 32, FTW_DEPTH | FTW_PHYS);
}

/* ---- copying and moving, in a child process (the window stays responsive) ----
 * The child counts what's to be copied, then copies it itself (so it can tell how far it's got), and
 * reports on a pipe: "T <bytes> <files>" once, then "P <bytes done> <name>" as it goes (a few times a
 * second at most); its exit status says whether everything went. */

static pid_t child = -1;
static int child_fd = -1;
static void (*child_done)(int ok, void *arg);
static void (*child_progress)(void *arg, long long done, long long total, const char *name);
static void *child_arg;
static long long child_total;
static char child_line[1200];
static size_t child_len;

int fs_busy(void)
{
	return child > 0;
}

void fs_cancel(void)
{
	if (child > 0)
		kill(child, SIGTERM);   /* (it removes the file it was half-way through, and stops) */
}

static void child_finished(void)
{
	ui_unwatch(child_fd);
	close(child_fd);
	child_fd = -1;
	int status = 0;
	pid_t r;
	while ((r = waitpid(child, &status, 0)) < 0 && errno == EINTR)
		;
	child = -1;
	if (child_done)
		child_done(r > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0, child_arg);
}

static void child_readable(void *arg)
{
	(void)arg;
	char buf[2048];
	ssize_t r = read(child_fd, buf, sizeof buf);
	if (r < 0 && (errno == EINTR || errno == EAGAIN))
		return;
	if (r <= 0) {
		child_finished();
		return;
	}
	for (ssize_t i = 0; i < r; i++) {
		if (buf[i] != '\n') {
			if (child_len < sizeof child_line - 1)
				child_line[child_len++] = buf[i];
			continue;
		}
		child_line[child_len] = 0;
		child_len = 0;
		long long a, b;
		int off = 0;
		if (child_line[0] == 'T' && sscanf(child_line + 1, "%lld %lld", &a, &b) == 2)
			child_total = a;
		else if (child_line[0] == 'P' && sscanf(child_line + 1, "%lld %n", &a, &off) == 1 && child_progress)
			child_progress(child_arg, a, child_total, child_line + 1 + off);
	}
}

/* --- the child's side --- */

static volatile sig_atomic_t cancelled;
static long long done_bytes;
static long now_ms_fs;
static char partial[4096];   /* (the file being written, removed if we're stopped) */

static void on_term(int sig)
{
	(void)sig;
	cancelled = 1;
}

static void report(const char *name, int force)
{
	long t = now_ms();
	if (!force && t - now_ms_fs < 150)
		return;
	now_ms_fs = t;
	char line[1200];
	int l = snprintf(line, sizeof line, "P %lld %.1000s\n", done_bytes, name);
	if (l > 0 && write(1, line, (size_t)l) < 0)
		cancelled = 1;   /* (the window's gone) */
}

static long long count_bytes;
static long long count_files;

static int count_one(const char *p, const struct stat *st, int flag, struct FTW *f)
{
	(void)p, (void)f;
	if (flag == FTW_F)
		count_bytes += st->st_size;
	count_files++;
	return cancelled;
}

static int copy_file(const char *src, const char *dst, const struct stat *st, const char *name)
{
	int in = open(src, O_RDONLY | O_CLOEXEC);
	if (in < 0)
		return -1;
	int out = open(dst, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, (st->st_mode & 07777) | S_IWUSR);
	if (out < 0) {
		close(in);
		return -1;
	}
	snprintf(partial, sizeof partial, "%s", dst);
	report(name, 1);
	int ok = 1, plain = 0;
	static char buf[1 << 20];
	for (;;) {
		if (cancelled) {
			ok = 0;
			break;
		}
		ssize_t n;
		if (!plain) {   /* (the kernel's copy first: reflinks and no trips through here, where it can) */
			n = copy_file_range(in, NULL, out, NULL, 1 << 22, 0);
			if (n < 0 && (errno == EXDEV || errno == EINVAL || errno == ENOSYS || errno == EOPNOTSUPP)) {
				plain = 1;
				continue;
			}
		} else {
			n = read(in, buf, sizeof buf);
			for (ssize_t w = 0; n > 0 && w < n;) {
				ssize_t k = write(out, buf + w, (size_t)(n - w));
				if (k < 0) {
					if (errno == EINTR)
						continue;
					n = -1;
					break;
				}
				w += k;
			}
		}
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0) {
			ok = 0;
			break;
		}
		if (n == 0)
			break;
		done_bytes += n;
		report(name, 0);
	}
	close(in);
	if (ok) {
		fchmod(out, st->st_mode & 07777);
		struct timespec ts[2] = {st->st_atim, st->st_mtim};
		futimens(out, ts);
	}
	if (close(out) != 0)
		ok = 0;
	if (!ok)
		unlink(dst);
	partial[0] = 0;
	return ok ? 0 : -1;
}

/* through gio (gvfs's mounts: see on_gvfs): `gio copy`, or `gio mkdir` for a folder; 0 when it worked */
static int gio_run(const char *what, const char *a, const char *b)
{
	pid_t p = fork();
	if (p == 0) {
		int nul = open("/dev/null", O_RDWR | O_CLOEXEC);
		if (nul >= 0) {
			dup2(nul, 0), dup2(nul, 1), dup2(nul, 2);   /* (stdout is the progress pipe: kept clear) */
		}
		if (b)
			execlp("gio", "gio", what, "--", a, b, (char *)NULL);
		else
			execlp("gio", "gio", what, "--", a, (char *)NULL);
		_exit(127);
	}
	if (p < 0)
		return -1;
	/* (looked in on every 50 ms, not waited on outright: a stop that comes in just before the wait isn't missed) */
	int ws, killed = 0;
	for (;;) {
		if (cancelled && !killed) {   /* (stopped: the copy with it) */
			kill(p, SIGTERM);
			killed = 1;
		}
		pid_t r = waitpid(p, &ws, WNOHANG);
		if (r == p)
			break;
		if (r < 0 && errno != EINTR)
			return -1;
		nanosleep(&(struct timespec){0, 50000000}, NULL);
	}
	if (WIFEXITED(ws) && WEXITSTATUS(ws) == 127)
		return -2;   /* (no gio to run) */
	return WIFEXITED(ws) && !WEXITSTATUS(ws) ? 0 : -1;
}

static int gio_copy_file(const char *src, const char *dst, const struct stat *st, const char *name)
{
	snprintf(partial, sizeof partial, "%s", dst);
	report(name, 1);
	int r = gio_run("copy", src, dst);
	partial[0] = 0;
	if (r == -2)   /* (without gio: the ordinary way, which may still work) */
		return copy_file(src, dst, st, name);
	if (r != 0) {   /* (what was half written, gone: as copy_file leaves nothing behind) */
		unlink(dst);
		return -1;
	}
	done_bytes += st->st_size;
	report(name, 0);
	return 0;
}

/* the folder's next, NULL at its end; or when no more of it can be read (*failed: it isn't all there is) */
static struct dirent *next_in(DIR *d, int *failed)
{
	errno = 0;
	struct dirent *de = readdir(d);
	if (!de && errno)
		*failed = 1;
	return de;
}

/* src to dst (which mustn't exist), folders and all; links copied as links */
static int copy_tree(const char *src, const char *dst)
{
	if (cancelled)
		return -1;
	struct stat st;
	if (lstat(src, &st) != 0)
		return -1;
	const char *name = strrchr(src, '/');
	name = name ? name + 1 : src;
	int gvfs = on_gvfs_dir(dst);   /* (only writing there needs gio: reading through FUSE works) */
	if (S_ISREG(st.st_mode))
		return gvfs ? gio_copy_file(src, dst, &st, name) : copy_file(src, dst, &st, name);
	if (S_ISLNK(st.st_mode)) {
		char to[4096];
		ssize_t l = readlink(src, to, sizeof to - 1);
		if (l < 0)
			return -1;
		to[l] = 0;
		return symlink(to, dst);
	}
	if (!S_ISDIR(st.st_mode)) {   /* (a pipe or a device: cp knows those) */
		pid_t p = fork();
		if (p == 0) {
			execlp("cp", "cp", "-a", "--", src, dst, (char *)NULL);
			_exit(127);
		}
		int ws;
		return p > 0 && waitpid(p, &ws, 0) == p && WIFEXITED(ws) && !WEXITSTATUS(ws) ? 0 : -1;
	}
	if (mkdir(dst, (st.st_mode & 07777) | S_IRWXU) != 0 && !(gvfs && gio_run("mkdir", dst, NULL) == 0))
		return -1;
	report(name, 1);
	DIR *d = opendir(src);
	if (!d)
		return -1;
	int failed = 0;
	struct dirent *de;
	while (!cancelled && (de = next_in(d, &failed))) {
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
			continue;
		char s2[4096], d2[4096];
		if (snprintf(s2, sizeof s2, "%s/%s", src, de->d_name) >= (int)sizeof s2 ||
		    snprintf(d2, sizeof d2, "%s/%s", dst, de->d_name) >= (int)sizeof d2) {
			failed = 1;
			continue;
		}
		failed |= copy_tree(s2, d2) != 0;
	}
	closedir(d);
	chmod(dst, st.st_mode & 07777);
	struct timespec ts[2] = {st.st_atim, st.st_mtim};
	utimensat(AT_FDCWD, dst, ts, 0);
	return failed || cancelled ? -1 : 0;
}

/* src over dst: put next to it under a passing name first, then in its place (dst kept if that fails) */
static int replace_one(const char *src, const char *dst, int move)
{
	struct stat ss, ds;
	if (lstat(src, &ss) != 0)
		return -1;
	char tmp[4200];
	const char *slash = strrchr(dst, '/');
	snprintf(tmp, sizeof tmp, "%.*s/.deskpad-replacing-%ld", slash ? (int)(slash - dst) : 1, slash ? dst : ".",
	         (long)getpid());   /* (without its name, which may be as long as names can be) */
	int moved = move && rename(src, tmp) == 0;
	if (!moved && copy_tree(src, tmp) != 0) {
		fs_delete(tmp);
		return -1;
	}
	if (lstat(dst, &ds) == 0 && (S_ISDIR(ds.st_mode) || S_ISDIR(ss.st_mode)) && fs_delete(dst) != 0) {
		/* (a file over a folder, or a folder over a file: that one goes first; files are just renamed over) */
		if (moved)
			rename(tmp, src);
		else
			fs_delete(tmp);
		return -1;
	}
	if (rename(tmp, dst) != 0) {
		if (moved)
			rename(tmp, src);
		else
			fs_delete(tmp);
		return -1;
	}
	return move && !moved ? fs_delete(src) : 0;
}

/* a folder onto a folder: its things into it, each over the one of its name there (folders into folders) */
static int merge_tree(const char *src, const char *dst, int move)
{
	DIR *d = opendir(src);
	if (!d)
		return -1;
	int failed = 0;
	struct dirent *de;
	while (!cancelled && (de = next_in(d, &failed))) {
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
			continue;
		char s2[4096], d2[4096];
		if (snprintf(s2, sizeof s2, "%s/%s", src, de->d_name) >= (int)sizeof s2 ||
		    snprintf(d2, sizeof d2, "%s/%s", dst, de->d_name) >= (int)sizeof d2) {
			failed = 1;
			continue;
		}
		struct stat ss, ds;
		int have = lstat(d2, &ds) == 0;
		if (lstat(s2, &ss) != 0)
			failed = 1;
		else if (have && S_ISDIR(ss.st_mode) && S_ISDIR(ds.st_mode))
			failed |= merge_tree(s2, d2, move) != 0;
		else if (have)
			failed |= replace_one(s2, d2, move) != 0;
		else if (move && fs_rename(s2, d2) == 0)
			continue;
		else if (copy_tree(s2, d2) != 0)
			failed = 1;
		else if (move)
			failed |= fs_delete(s2) != 0;
	}
	closedir(d);
	if (move && !failed && !cancelled)
		rmdir(src);   /* (emptied: gone, as a move leaves nothing behind) */
	return failed || cancelled ? -1 : 0;
}

/* where an item goes (dest), by what's to be done with it; 0 when it's left where it is */
static int dest_of(const char *path, const char *dir, int move, int act, char *dest, size_t n)
{
	const char *base = strrchr(path, '/');
	base = base ? base + 1 : path;
	char src_dir[4096], name[1024];
	snprintf(src_dir, sizeof src_dir, "%.*s", (int)(base - path - 1), path);
	if (act == XF_SKIP || (move && !strcmp(src_dir, dir)))
		return 0;   /* (skipped; moved to where it is: nothing to do) */
	if (act == XF_REPLACE)
		snprintf(name, sizeof name, "%s", base);
	else if (act == XF_KEEP)
		fs_numbered(dir, base, name, sizeof name);
	else
		fs_unique(dir, base, act == XF_AUTO && !move && !strcmp(src_dir, dir), name, sizeof name);
	snprintf(dest, n, "%s/%s", dir, name);
	return 1;
}

static int run_transfer(char **paths, int n, const char *dir, int move, const unsigned char *acts)
{
	struct sigaction sa = {0};
	sa.sa_handler = on_term;
	sigaction(SIGTERM, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	for (int i = 0; i < n; i++)
		nftw(paths[i], count_one, 32, FTW_PHYS);
	char line[64];
	int l = snprintf(line, sizeof line, "T %lld %lld\n", count_bytes, count_files);
	if (write(1, line, (size_t)l) < 0)
		return 1;
	int failed = 0;
	for (int i = 0; i < n && !cancelled; i++) {
		char dest[5200];
		struct stat ss, ds;
		if (!dest_of(paths[i], dir, move, acts[i], dest, sizeof dest))
			continue;
		if (acts[i] == XF_REPLACE && lstat(dest, &ds) == 0) {   /* (over the one there) */
			if (lstat(paths[i], &ss) == 0 && S_ISDIR(ss.st_mode) && S_ISDIR(ds.st_mode))
				failed |= merge_tree(paths[i], dest, move) != 0;
			else
				failed |= replace_one(paths[i], dest, move) != 0;
			continue;
		}
		if (move && fs_rename(paths[i], dest) == 0)
			continue;
		if (copy_tree(paths[i], dest) != 0) {
			failed = 1;
			if (cancelled && partial[0])
				unlink(partial);
			continue;
		}
		if (move)   /* (moved to another disk: copied, then the original deleted) */
			failed |= fs_delete(paths[i]) != 0;
	}
	report("", 1);
	return failed || cancelled;
}

/* is dir the folder path, or somewhere under it, by whatever links it's reached? */
static int inside(const char *dir, const char *path)
{
	struct stat want, st;
	char up[PATH_MAX];
	if (lstat(path, &want) != 0 || !S_ISDIR(want.st_mode) || !realpath(dir, up))
		return 0;
	for (;;) {
		if (stat(up, &st) == 0 && st.st_dev == want.st_dev && st.st_ino == want.st_ino)
			return 1;
		char *slash = strrchr(up, '/');
		if (!slash || !up[1])
			return 0;
		*(slash == up ? slash + 1 : slash) = 0;
	}
}

int fs_transfer(char **paths, int n, const char *dir, int move, const unsigned char *acts,
                void (*done)(int ok, void *arg),
                void (*progress)(void *arg, long long done, long long total, const char *name), void *arg)
{
	if (child > 0)
		return -1;
	/* moves within the same disk: a rename, at once (over a file of its name too: rename() does that) */
	int left = 0, bad = 0;
	char **rest = calloc((size_t)(n ? n : 1), sizeof *rest);
	unsigned char *rest_acts = calloc((size_t)(n ? n : 1), 1);
	if (!rest || !rest_acts) {
		free(rest);
		free(rest_acts);
		return -1;
	}
	for (int i = 0; i < n; i++) {
		int act = acts ? acts[i] : XF_AUTO;
		if (inside(dir, paths[i])) {   /* (a folder into itself: never) */
			bad = 1;
			continue;
		}
		char dest[5200];
		if (!dest_of(paths[i], dir, move, act, dest, sizeof dest))
			continue;
		struct stat ss, ds;
		int over = act == XF_REPLACE && lstat(dest, &ds) == 0;
		if (move && (!over || (lstat(paths[i], &ss) == 0 && !S_ISDIR(ss.st_mode) && !S_ISDIR(ds.st_mode))) &&
		    (over ? rename(paths[i], dest) : fs_rename(paths[i], dest)) == 0)
			continue;
		rest_acts[left] = (unsigned char)act;
		rest[left++] = paths[i];
	}
	if (!left) {
		free(rest);
		free(rest_acts);
		if (done)
			done(!bad, arg);
		return 0;
	}
	int fds[2];
	if (pipe(fds) != 0) {
		free(rest);
		free(rest_acts);
		return -1;
	}
	child_done = done;
	child_progress = progress;
	child_arg = arg;
	child_total = 0;
	child_len = 0;
	child = fork();
	if (child < 0) {
		close(fds[0]);
		close(fds[1]);
		free(rest);
		free(rest_acts);
		return -1;
	}
	if (child == 0) {   /* the copies (and moves to other disks), one after the other */
		close(fds[0]);
		dup2(fds[1], 1);
		close(fds[1]);
		_exit(run_transfer(rest, left, dir, move, rest_acts) | bad);
	}
	close(fds[1]);
	fcntl(fds[0], F_SETFD, FD_CLOEXEC);
	child_fd = fds[0];
	ui_watch(child_fd, child_readable, NULL);
	free(rest);
	free(rest_acts);
	return 0;
}
