/* pacman's downloaded packages: see pkgcache.h */
#define _GNU_SOURCE
#include "pkgcache.h"

#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int pkgcache_busy(const char *local, const char *proc)
{
	char p[PATH_MAX], name[32];
	snprintf(p, sizeof p, "%s/../db.lck", local);
	if (access(p, F_OK) == 0)
		return 1;
	DIR *d = opendir(proc);
	struct dirent *e;
	int busy = 0;
	while (d && !busy && (e = readdir(d))) {
		if (!isdigit((unsigned char)e->d_name[0]))
			continue;
		snprintf(p, sizeof p, "%s/%s/comm", proc, e->d_name);
		FILE *f = fopen(p, "r");
		if (!f)
			continue;
		busy = fgets(name, sizeof name, f) && !strcmp(name, "pacman\n");
		fclose(f);
	}
	if (d)
		closedir(d);
	return busy;
}

int pkgcache_old(const char *path, const char *local)
{
	const char *f = strrchr(path, '/') + 1;
	struct stat st;
	if (lstat(path, &st) != 0)
		return 0;
	if (S_ISDIR(st.st_mode))
		return strlen(f) == 15 && !strncmp(f, "download-", 9) && strspn(f + 9, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789") == 6;
	char base[NAME_MAX + 1], p[PATH_MAX];
	snprintf(base, sizeof base, "%s", f);
	char *t = strstr(base, ".pkg.tar.");
	if (!S_ISREG(st.st_mode) || !t)
		return 0;
	*t = 0;
	char *arch = strrchr(base, '-');
	if (!arch || arch == base)
		return 0;
	*arch = 0;
	snprintf(p, sizeof p, "%s/%s", local, base);
	return stat(p, &st) != 0;
}
