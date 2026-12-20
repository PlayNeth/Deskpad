/* The programs used most, for the Start menu's left column: each time one starts (its first window, matched to its
 * desktop file), its count goes up. Kept in ~/.local/share/deskpad/frequent, one "count id" a line; when a count
 * passes 1000 they're all halved, so what's used lately weighs more than what was used long ago. */
#include "deskpad.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_FREQ 64

typedef struct { char id[128]; int count; } Freq;

static void freq_path(char *out, size_t n)
{
	const char *d = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
	if (d && *d == '/')
		snprintf(out, n, "%s/deskpad/frequent", d);
	else
		snprintf(out, n, "%s/.local/share/deskpad/frequent", home ? home : "");
}

static int freq_load(Freq *f, int max)
{
	char path[1024], line[256];
	freq_path(path, sizeof path);
	FILE *fp = fopen(path, "r");
	int n = 0;
	while (fp && n < max && fgets(line, sizeof line, fp)) {
		int c;
		char id[128];
		if (sscanf(line, "%d %127s", &c, id) == 2 && c > 0) {
			f[n].count = c;
			snprintf(f[n].id, sizeof f[n].id, "%s", id);
			n++;
		}
	}
	if (fp)
		fclose(fp);
	return n;
}

static int by_count(const void *a, const void *b)
{
	const Freq *x = a, *y = b;
	return y->count - x->count;
}

void frequent_count(const char *id)
{
	if (!id || !*id || strlen(id) >= 128 || strpbrk(id, " \t\n"))
		return;
	Freq f[MAX_FREQ + 1];
	int n = freq_load(f, MAX_FREQ), at = -1;
	for (int i = 0; i < n; i++)
		if (!strcmp(f[i].id, id))
			at = i;
	if (at < 0) {
		if (n == MAX_FREQ) {   /* (full: the least used gives way) */
			qsort(f, (size_t)n, sizeof *f, by_count);
			n--;
		}
		at = n++;
		snprintf(f[at].id, sizeof f[at].id, "%s", id);
		f[at].count = 0;
	}
	if (++f[at].count > 1000)
		for (int i = 0; i < n; i++)
			f[i].count = (f[i].count + 1) / 2;
	qsort(f, (size_t)n, sizeof *f, by_count);
	char path[1024], tmp[1100];
	freq_path(path, sizeof path);
	char *slash = strrchr(path, '/');
	if (slash) {   /* (its folder made, the first time) */
		*slash = 0;
		char mk[1100];
		snprintf(mk, sizeof mk, "%s", path);
		for (char *p = mk + 1; *p; p++)
			if (*p == '/') {
				*p = 0;
				mkdir(mk, 0700);
				*p = '/';
			}
		mkdir(mk, 0700);
		*slash = '/';
	}
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	FILE *fp = fopen(tmp, "w");
	if (!fp)
		return;
	for (int i = 0; i < n; i++)
		fprintf(fp, "%d %s\n", f[i].count, f[i].id);
	if (fclose(fp) == 0)
		rename(tmp, path);
	else
		unlink(tmp);
}

int frequent_list(char ids[][128], int max)
{
	Freq f[MAX_FREQ];
	int n = freq_load(f, MAX_FREQ);
	qsort(f, (size_t)n, sizeof *f, by_count);
	int k = 0;
	for (int i = 0; i < n && k < max; i++)
		snprintf(ids[k++], 128, "%.127s", f[i].id);
	return k;
}
