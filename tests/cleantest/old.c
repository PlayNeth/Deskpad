/* old CACHE LOCAL PROC: what Disk Cleanup would count of pacman's downloaded packages, a name a line, and how many folders its
 * downloads left behind (on stderr); "busy" when pacman is at work */
#include "pkgcache.h"

#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
	if (argc < 4)
		return 2;
	if (pkgcache_busy(argv[2], argv[3])) {
		puts("busy");
		return 0;
	}
	DIR *d = opendir(argv[1]);
	struct dirent *e;
	char p[PATH_MAX];
	while (d && (e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		snprintf(p, sizeof p, "%s/%s", argv[1], e->d_name);
		if (pkgcache_old(p, argv[2]))
			puts(e->d_name);
	}
	if (d)
		closedir(d);
	fprintf(stderr, "%d\n", pkgcache_folders(argv[1]));
	return 0;
}
