/* rename FOLDER: several files renamed at once (apps/explorer/rename.c), thousands of times over among a few names, so that they
 * swap, go round and meet others: each against what it should be called; none lost, none written over, and undone, all as it was.
 * Some are gone by the time they're renamed: the others go on. Prints problems only */
#include "explorer.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SAY(...) (printf(__VA_ARGS__), bad++)
static int bad, open_;

/* what rename.c needs of the rest: the undo's list, kept here */
static char *did[200][2];
static int ndid;
void undo_begin(int kind) { ndid = 0, open_ = kind == UNDO_RENAME; }
void undo_add(const char *from, const char *to) { if (open_ && ndid < 200) did[ndid][0] = strdup(from), did[ndid++][1] = strdup(to); }
void undo_end(void) { open_ = 0; }
void ui_message(const char *title, const char *text) { SAY("said: %s: %s\n", title, text); }
const char *i18n(const char *s) { return s; }

static char root[600];
static const char *const pool[] = {"a.jpg", "b.jpg", "c.png", "README", "x.tar.gz", "Trip.jpg", "Trip (1).jpg", "Trip (2).jpg", "Trip (3).jpg", "Trip (1).png",
                                   "Trip (2)", "Trip (4).tar.gz", ".hid", "v 2.5", "\xc3\xa9.JPG", "Trip (5).JPG"};
enum { N = sizeof pool / sizeof *pool };
static const char *const wants[] = {"Trip.jpg", "Trip", "Trip.JPG", "Trip 2.5", "Trip (1).jpg", "b.jpg", "Trip.tar.gz", ".hid", "\xc3\xa9.txt"};
/* (each one's stem and extension, by hand: what they're to be numbered as) */
static const char *const stems[] = {"Trip", "Trip", "Trip", "Trip 2.5", "Trip (1)", "b", "Trip", ".hid", "\xc3\xa9"};
static const char *const exts[N] = {".jpg", ".jpg", ".png", "", ".tar.gz", ".jpg", ".jpg", ".jpg", ".jpg", ".png", "", ".tar.gz", "", ".5", ".JPG", ".JPG"};

static char *at(int folder, const char *name)
{
	static char p[8][1024];
	static int k;
	k = (k + 1) % 8;
	snprintf(p[k], sizeof p[k], "%s/%d/%s", root, folder, name);
	return p[k];
}

static int holds(const char *path)   /* (whose file it is: its number is in it; -1: none's there) */
{
	int who = -1;
	FILE *f = fopen(path, "r");
	if (f) {
		if (fscanf(f, "%d", &who) != 1)
			who = -2;
		fclose(f);
	}
	return who;
}

static int count(int folder)
{
	int n = 0;
	DIR *d = opendir(at(folder, ""));
	for (struct dirent *e; d && (e = readdir(d));) {
		if (!strncmp(e->d_name, ".rename-", 8))
			SAY("%s was left behind\n", e->d_name);
		n += strcmp(e->d_name, ".") && strcmp(e->d_name, "..");
	}
	if (d)
		closedir(d);
	return n;
}

static void once(int round, unsigned seed)
{
	srand(seed);
	char *paths[2 * N], *now[2 * N];
	int who[2 * N], n = 0, there[2] = {0}, gone = rand() % 4 == 0, lost = 0, two = rand() % 3 == 0;
	for (int f = 0; f < 2; f++)
		for (int i = 0; i < N; i++) {
			unlink(at(f, pool[i]));
			if (rand() % 3 == 0 || (f && !two))
				continue;
			FILE *o = fopen(at(f, pool[i]), "w");
			fprintf(o, "%d", f * N + i);
			fclose(o), there[f]++;
			if (rand() % 2)
				paths[n] = strdup(at(f, pool[i])), who[n++] = f * N + i;
		}
	for (int i = n - 1; i > 0; i--) {   /* (in any order) */
		int k = rand() % (i + 1), w = who[i];
		char *t = paths[i];
		paths[i] = paths[k], paths[k] = t, who[i] = who[k], who[k] = w;
	}
	if (n < 2) {
		while (n)
			free(paths[--n]);
		return;
	}
	int first = rand() % n, w = rand() % (int)(sizeof wants / sizeof *wants), err = 0;
	const char *stem = who[first] % N == 13 && w == 3 ? "Trip 2" : stems[w];   /* ("v 2.5" as "Trip 2.5": the same extension) */
	char want[2 * N][1024];   /* (what each should be called) */
	for (int t = -1, k = 0; t < n; t++) {
		int i = t < 0 ? first : t, f = who[i] / N;
		if (t == first)
			continue;
		for (;; k++) {
			char name[300], num[20] = "";
			if (k)
				snprintf(num, sizeof num, " (%d)", k);
			snprintf(name, sizeof name, "%s%s%s", stem, num, t < 0 ? wants[w] + strlen(stem) : exts[who[i] % N]);
			snprintf(want[i], sizeof want[i], "%s", at(f, name));
			int other = holds(want[i]), mine = 0;
			for (int j = 0; j < n; j++)
				mine |= other == who[j];
			if (other < 0 || mine)
				break;
		}
		k++;
	}
	if (gone)
		unlink(paths[lost = rand() % n]), there[who[lost] / N]--;
	int failed = rename_several(paths, n, first, wants[w], now, &err);
	if (gone ? failed < 1 && strcmp(want[lost], paths[lost]) : failed != 0)
		SAY("round %d: %d failed (%s)\n", round, failed, strerror(err));
	for (int i = 0; i < n; i++) {
		if (!now[i])
			SAY("round %d: nobody says where %s is\n", round, paths[i]);
		else if (!(gone && i == lost) && holds(now[i]) != who[i])
			SAY("round %d: %s isn't at %s\n", round, paths[i], now[i]);
		if (!gone && now[i] && strcmp(now[i], want[i]))
			SAY("round %d, \"%s\" over %s: %s became %s, not %s\n", round, wants[w], paths[first], paths[i], now[i], want[i]);
	}
	for (int f = 0; f < 2; f++) {
		if (count(f) != there[f])
			SAY("round %d: %d files where there were %d\n", round, count(f), there[f]);
		for (int i = 0; i < N; i++) {   /* (those that weren't chosen) */
			int chosen = 0, h = holds(at(f, pool[i]));
			for (int j = 0; j < n; j++)
				chosen |= who[j] == f * N + i || who[j] == h;
			if (!chosen && h >= 0 && h != f * N + i)
				SAY("round %d: %s was written over\n", round, pool[i]);
		}
	}
	while (ndid) {
		if (fs_rename(did[ndid - 1][1], did[ndid - 1][0]) != 0)
			SAY("round %d: %s couldn't be undone\n", round, did[ndid - 1][1]);
		ndid--, free(did[ndid][0]), free(did[ndid][1]);
	}
	for (int i = 0; i < n; i++) {
		if (!(gone && i == lost) && holds(paths[i]) != who[i])
			SAY("round %d: undone, %s isn't what it was\n", round, paths[i]);
		free(paths[i]), free(now[i]);
	}
}

int main(int argc, char **argv)
{
	snprintf(root, sizeof root, "%s", argc > 1 ? argv[1] : ".");
	mkdir(at(0, ""), 0755), mkdir(at(1, ""), 0755);
	static const struct { const char *name; int stem; } s[] = {{"a.jpg", 1}, {"a.tar.gz", 1}, {".hid", 4}, {"a", 1}, {".tar.gz", 4}, {"a.b.c", 3}, {"", 0}};
	for (int i = 0; i < (int)(sizeof s / sizeof *s); i++)
		if (fs_stem(s[i].name) != s[i].stem)
			SAY("%s: its name is %d long, before the extension\n", s[i].name, fs_stem(s[i].name));
	for (int i = 0; i < 6000 && bad < 20; i++)
		once(i, (unsigned)i * 7919u + 1);
	/* one too long: nothing's touched; a folder's "2.5" is its name's */
	char longer[256] = "", *two[2], *now[2];
	memset(longer, 'y', 253), longer[253] = 0;
	for (int i = 0; i < N; i++)
		unlink(at(0, pool[i]));
	fclose(fopen(two[0] = strdup(at(0, "a.jpg")), "w")), mkdir(two[1] = strdup(at(0, "folder.d")), 0755);
	int err = 0;
	if (rename_several(two, 2, 0, longer, now, &err) != -1 || err != ENAMETOOLONG || count(0) != 2 || access(two[0], F_OK))
		SAY("a name that's too long with its number: %s\n", strerror(err));
	if (rename_several(two, 2, 1, "Version 2.x", now, &err) != 0 || strcmp(strrchr(now[1], '/'), "/Version 2.x") || strcmp(strrchr(now[0], '/'), "/Version 2.x (1).jpg"))
		SAY("a folder and a file: %s, %s\n", now[1], now[0]);
	if (fs_rename(now[0], now[1]) == 0 || errno != EEXIST)
		SAY("a file was renamed over a folder\n");
	while (ndid)
		ndid--, free(did[ndid][0]), free(did[ndid][1]);
	for (int i = 0; i < 2; i++)
		free(two[i]), free(now[i]);
	return bad != 0;
}
