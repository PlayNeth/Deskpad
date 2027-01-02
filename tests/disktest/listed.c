/* listed: Disk Defragmenter's list of volumes while what's mounted changes. The window itself (apps/defrag/main.c), with a
 * mount table of its own (the file TABLE); that it has changed is told by the kernel, with something mounted in a namespace
 * of the test's own. Prints problems only.
 *   unshare -rm ./listed FOLDER */
#define _GNU_SOURCE
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int loads;
static char table[500], folder[400], heard_text[1000];

static FILE *table_open(const char *path, const char *mode)
{
	if (strcmp(path, "/proc/self/mountinfo"))
		return fopen(path, mode);
	loads++;
	return fopen(table, mode);
}

static void heard(const char *title, const char *text)
{
	(void)title;
	snprintf(heard_text, sizeof heard_text, "%s", text);
}

#define fopen(p, m) table_open(p, m)
#define ui_message heard
#define main defrag_main
#include DEFRAG_MAIN
#undef main
#undef fopen

static void volumes(int a, int b)   /* which of two there are */
{
	FILE *f = fopen(table, "w");
	if (!f)
		exit(2);
	if (a)
		fprintf(f, "1 0 8:1 / %s/a rw - ext4 /dev/pretend1 rw\n", folder);
	if (b)
		fprintf(f, "2 0 8:2 / %s/b rw - ext4 /dev/pretend2 rw\n", folder);
	fclose(f);
}

static void mounted(void)   /* (anything: the kernel tells of it) */
{
	char c[600];
	snprintf(c, sizeof c, "mount -t tmpfs none '%s/m'", folder);
	if (system(c))
		printf("nothing can be mounted here\n");
}

static const char *chosen(void) { return cur() ? cur()->dev : "none"; }

static void step(void *arg)
{
	static int at, was;
	(void)arg;
	int ms = 900;
	switch (at++) {
	case 0:
		if (loads != 1 || strcmp(chosen(), "/dev/pretend1"))
			printf("at first: read %d times, %s is chosen\n", loads, chosen());
		list->value = 1, was = loads;
		break;
	case 1:
		if (loads != was)
			printf("nothing has changed, and the list was read again\n");
		volumes(0, 1), mounted();   /* (the one before it goes: another place in the list) */
		break;
	case 2:
		if (strcmp(chosen(), "/dev/pretend2") || loads != was + 1)
			printf("one unmounted: read %d more times, and %s is chosen, not the one that was\n", loads - was, chosen());
		volumes(1, 0), mounted();
		break;
	case 3:
		if (nvols < 1 || strcmp(vols[0].dev, "/dev/pretend1") || strcmp(chosen(), "none") || !btn[1]->disabled)
			printf("the one chosen unmounted: %s is, and it can%s be optimized\n", chosen(), btn[1]->disabled ? "'t" : "");
		list->value = 0;
		analyze(0, 0);   /* (its folder isn't there) */
		ms = 2500;
		break;
	case 4:
		if (!strstr(heard_text, "No such file"))
			printf("a volume that's gone, analyzed: it said \"%s\"\n", heard_text);
		ui_quit();
		return;
	}
	ui_timer(ms, step, NULL);
}

int main(int argc, char **argv)
{
	snprintf(folder, sizeof folder, "%s", argc > 1 ? argv[1] : ".");
	snprintf(table, sizeof table, "%s/table", folder);
	volumes(1, 1);
	ui_timer(900, step, NULL);
	return defrag_main(1, argv);
}
