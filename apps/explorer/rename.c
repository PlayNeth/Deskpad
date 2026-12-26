/* Files given other names, one or several at once, and never over another: the window's (ops.c) and the desktop's
 * (desktop_ops.c). Several get one name with numbers after it, as Windows XP's did: the one typed over "Trip.jpg", the
 * others, in their order, "Trip (1).jpg", "Trip (2).png"..., each with its own extension. A number that a file outside
 * the selection has already is passed over; one that's in the selection gives its name up, so they may well swap. */
#define _GNU_SOURCE   /* (renameat2) */
#include "explorer.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

/* how much of a file's name comes before its extension (".tar.gz" is one) */
int fs_stem(const char *name)
{
	const char *dot = strrchr(name, '.');
	int stem = dot && dot != name ? (int)(dot - name) : (int)strlen(name);
	return stem > 4 && !strncmp(name + stem - 4, ".tar", 4) ? stem - 4 : stem;
}

int fs_rename(const char *from, const char *to)
{
	struct stat st, was;
	if (renameat2(AT_FDCWD, from, AT_FDCWD, to, RENAME_NOREPLACE) == 0)
		return 0;
	if (errno == EEXIST) {   /* (FAT and the like: "photo.jpg" is there as "Photo.jpg" too, the one file and no second link to it) */
		if (lstat(from, &was) == 0 && lstat(to, &st) == 0 && was.st_dev == st.st_dev && was.st_ino == st.st_ino &&
		    (S_ISDIR(st.st_mode) || st.st_nlink == 1))
			return rename(from, to);
		errno = EEXIST;
		return -1;
	}
	if (errno != EINVAL && errno != ENOSYS)
		return -1;
	if (lstat(to, &st) == 0) {   /* (a disk that can't be asked so, a network's say: looked first) */
		errno = EEXIST;
		return -1;
	}
	return rename(from, to);
}

typedef struct {
	const char *from;
	char *to;
	int next;       /* (the one that has its new name now, and is to give it up first; -1: nobody) */
	int seen;
} Move;

typedef struct { const char *path; int i; } At;

static int by_path(const void *a, const void *b) { return strcmp(((const At *)a)->path, ((const At *)b)->path); }

static int whose(const At *at, int n, const char *path)
{
	At key = {path, 0};
	const At *a = bsearch(&key, at, (size_t)n, sizeof *at, by_path);
	return a ? a->i : -1;
}

/* is what comes after the stem an extension, or just the name's ("Version 2.5")? */
static int is_ext(const char *ext, const char *was)
{
	int letters = 0;
	if (*ext && !strcasecmp(ext, was))
		return 1;
	for (const char *p = ext; *p; p++) {
		if (*p != '.' && !isalnum((unsigned char)*p))
			return 0;
		letters |= isalpha((unsigned char)*p);
	}
	return letters && strlen(ext) <= 11;
}

static int is_dir(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/* "folder of `path`/stem (k)ext" (k 0: no number); -1 when that's too long */
static int name_as(const char *path, int stem, const char *want, int k, const char *ext, char *out, size_t n)
{
	int dir = (int)(strrchr(path, '/') + 1 - path);
	char num[24] = "";
	if (k)
		snprintf(num, sizeof num, " (%d)", k);
	if (stem + strlen(num) + strlen(ext) > NAME_MAX || (size_t)snprintf(out, n, "%.*s%.*s%s%s", dir, path, stem, want, num, ext) >= n) {
		errno = ENAMETOOLONG;
		return -1;
	}
	return 0;
}

/* the new name of each, into m: -1 (errno) when one can't be */
static int plan(Move *m, const At *at, int n, int first, const char *want)
{
	const char *base = strrchr(m[first].from, '/') + 1;
	int folder = is_dir(m[first].from), stem = folder ? (int)strlen(want) : fs_stem(want);
	const char *ext = want + stem;
	if (!folder && !is_ext(ext, base + fs_stem(base)))
		stem = (int)strlen(want);
	char to[PATH_MAX];
	struct stat st;
	for (int t = -1, k = 0; t < n; t++) {   /* (the one that was typed over, then the others as they come) */
		int i = t < 0 ? first : t;
		if (t == first)
			continue;
		const char *b = strrchr(m[i].from, '/') + 1, *e = t < 0 ? ext : is_dir(m[i].from) ? "" : b + fs_stem(b);
		for (;; k++) {
			if (t < 0 && !k ? name_as(m[i].from, (int)strlen(want), want, 0, "", to, sizeof to) :
			                  name_as(m[i].from, stem, want, k, t < 0 ? want + stem : e, to, sizeof to))
				return -1;
			if (lstat(to, &st) != 0 || whose(at, n, to) >= 0)
				break;
		}
		k++;
		if (!(m[i].to = strdup(to)))
			return -1;
	}
	return 0;
}

static int step(const char *from, const char *to, int *err)
{
	if (fs_rename(from, to) != 0) {
		*err = *err ? *err : errno;   /* (the first is why: those after it may only be waiting for its name) */
		return -1;
	}
	undo_add(from, to);
	return 0;
}

/* out of the way, for the ones that swap names (where it is, in out) */
static int aside(const char *path, char *out, size_t n, int *err)
{
	int dir = (int)(strrchr(path, '/') + 1 - path);
	for (int k = 0; k < 1000; k++) {
		int e = 0;
		if ((size_t)snprintf(out, n, "%.*s.rename-%d-%d", dir, path, (int)getpid(), k) >= n)
			e = ENAMETOOLONG;
		else if (step(path, out, &e) == 0)
			return 0;
		if (e != EEXIST) {
			*err = *err ? *err : e;
			break;
		}
	}
	return -1;
}

int rename_several(char *const *paths, int n, int first, const char *want, char **now, int *err)
{
	Move *m = calloc((size_t)n, sizeof *m);
	At *at = calloc((size_t)n, sizeof *at);
	int *line = malloc((size_t)n * sizeof *line), failed = 0, ok = m && at && line;
	*err = ok ? 0 : ENOMEM;
	for (int i = 0; i < n; i++)
		now[i] = NULL;
	for (int i = 0; ok && i < n; i++)
		m[i].from = at[i].path = paths[i], at[i].i = i;
	if (ok)
		qsort(at, (size_t)n, sizeof *at, by_path);
	if (ok && plan(m, at, n, first, want) != 0)
		*err = errno, ok = 0;
	for (int i = 0; ok && i < n; i++)
		m[i].next = strcmp(m[i].from, m[i].to) ? whose(at, n, m[i].to) : -1;
	if (ok)
		undo_begin(UNDO_RENAME);
	for (int i = 0; ok && i < n; i++) {
		/* each after the one whose name it takes: down the line to the last, and back; one that ends where it began goes
		   round, and its first is put aside. (No two take the same name, so nothing joins a line half way.) */
		int len = 0, round = 0, stuck = 0;
		char tmp[PATH_MAX] = "";
		for (int j = i; j >= 0 && !m[j].seen; j = m[j].next)
			m[j].seen = 1, line[len++] = j;
		if (len > 1 && m[line[len - 1]].next == i) {
			round = 1;
			stuck = aside(m[i].from, tmp, sizeof tmp, err) != 0;
		}
		while (len-- > 0) {
			Move *v = &m[line[len]];
			const char *from = !len && round ? tmp : v->from, *to = v->to;
			if (!len && stuck) {   /* (it stayed, or was gone: what has its name by now is another) */
				now[i] = strdup(v->from);
				failed++;
				continue;
			}
			if (strcmp(from, to) && step(from, to, err) != 0) {
				failed++;
				to = from;
				if (from == tmp) {   /* (never left with a name nobody gave it: its own again, or the next that's free) */
					int k = 1, stem = is_dir(tmp) ? (int)strlen(strrchr(v->from, '/') + 1) : fs_stem(strrchr(v->from, '/') + 1);
					char other[PATH_MAX];
					const char *b = strrchr(v->from, '/') + 1;
					if (step(tmp, v->from, err) == 0)
						to = v->from;
					else
						for (; to == tmp && k < 10000 && name_as(v->from, stem, b, k, b + stem, other, sizeof other) == 0; k++)
							if (step(tmp, other, err) == 0)
								to = other;
					now[line[len]] = strdup(to);
					continue;
				}
			}
			now[line[len]] = strdup(to);
		}
	}
	if (ok)
		undo_end();
	for (int i = 0; m && i < n; i++)
		free(m[i].to);
	free(m), free(at), free(line);
	return ok ? failed : -1;
}

void rename_failed(int failed, int err)
{
	char msg[512];
	if (failed < 0 && err == ENAMETOOLONG)
		snprintf(msg, sizeof msg, "%s", _("That name is too long."));
	else
		snprintf(msg, sizeof msg, "%s\n\n%s.", failed < 0 ? _("The file couldn't be renamed.") : _("Some of the files couldn't be renamed."), strerror(err));
	ui_message(_("Rename"), msg);
}
