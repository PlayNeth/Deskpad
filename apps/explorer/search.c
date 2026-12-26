/* Explorer's search: the files whose names hold what's typed, in a folder and the ones under it, found in a thread
 * of their own (a big tree takes a while) and handed over as they come. Case doesn't matter; links aren't followed
 * (a loop of them would never end); hidden files are looked in only when they're shown. A search started anew
 * makes the one before it stop, and anything it still finds is dropped. */
#define _GNU_SOURCE
#include "explorer.h"

#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_RESULTS 10000

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned gen;          /* (the search wanted now; a thread with another number stops) */
static char **found;          /* (what's been found and not taken yet) */
static int nfound, cfound, done_gen = -1, active;
static int wake[2] = {-1, -1};
static void (*arrived)(void);

typedef struct { unsigned gen; char *root, *query; int hidden, count; } Ctx;
static __thread Ctx *me;      /* (nftw's callback has no argument of its own) */

static void signal_main(void)
{
	char c = 1;
	if (wake[1] >= 0 && write(wake[1], &c, 1) < 0) {
		/* (full: a wake-up is waiting already) */
	}
}

static int visit(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
	(void)st, (void)flag;
	Ctx *c = me;
	if (__atomic_load_n(&gen, __ATOMIC_RELAXED) != c->gen)
		return FTW_STOP;   /* (another search: this one's done with) */
	if (ftw->level == 0)
		return FTW_CONTINUE;   /* (the folder searched itself isn't a result) */
	const char *name = path + ftw->base;
	if (name[0] == '.' && !c->hidden)
		return flag == FTW_D ? FTW_SKIP_SUBTREE : FTW_CONTINUE;
	/* (the kernel's own: no files of anyone's in them, and /proc goes on for ever) */
	if (flag == FTW_D && (!strcmp(path, "/proc") || !strcmp(path, "/sys") || !strcmp(path, "/dev") || !strcmp(path, "/run")))
		return FTW_SKIP_SUBTREE;
	char low[1024];
	i18n_fold(name, low, sizeof low);
	if (strstr(low, c->query)) {
		char *copy = strdup(path);
		int first = 0;
		pthread_mutex_lock(&lock);
		if (copy && gen == c->gen && nfound < MAX_RESULTS) {
			if (nfound == cfound) {
				int nc = cfound ? cfound * 2 : 64;
				char **nv = realloc(found, (size_t)nc * sizeof *nv);
				if (nv)
					found = nv, cfound = nc;
			}
			if (nfound < cfound) {
				found[nfound++] = copy;
				copy = NULL;
				first = nfound == 1;
			}
		}
		pthread_mutex_unlock(&lock);
		free(copy);
		if (++c->count >= MAX_RESULTS)
			return FTW_STOP;
		if (first)   /* (the first since they were last taken: the list grows as it goes) */
			signal_main();
	}
	return FTW_CONTINUE;
}

static void *worker(void *arg)
{
	Ctx *c = arg;
	me = c;
	nftw(c->root, visit, 32, FTW_PHYS | FTW_ACTIONRETVAL);
	pthread_mutex_lock(&lock);
	if (gen == c->gen)
		done_gen = (int)c->gen;
	pthread_mutex_unlock(&lock);
	signal_main();
	free(c->root);
	free(c->query);
	free(c);
	return NULL;
}

static void readable(void *arg)
{
	(void)arg;
	char buf[256];
	while (read(wake[0], buf, sizeof buf) > 0)
		;
	if (arrived)
		arrived();
}

void search_start(const char *root, const char *query, int hidden, void (*on_found)(void))
{
	if (wake[0] < 0) {
		if (pipe2(wake, O_CLOEXEC | O_NONBLOCK) != 0)
			return;
		ui_watch(wake[0], readable, NULL);
	}
	arrived = on_found;
	Ctx *c = calloc(1, sizeof *c);
	pthread_mutex_lock(&lock);
	for (int i = 0; i < nfound; i++)   /* (the last search's, not taken: dropped) */
		free(found[i]);
	nfound = 0;
	unsigned g = __atomic_add_fetch(&gen, 1, __ATOMIC_RELAXED);
	active = 1;
	if (!c) {
		done_gen = (int)g;
		active = 0;
	}
	pthread_mutex_unlock(&lock);
	if (!c)
		return;
	char low[1024];
	i18n_fold(query, low, sizeof low);
	c->gen = g, c->hidden = hidden, c->root = strdup(root), c->query = strdup(low);
	pthread_t t;
	if (!c->root || !c->query || pthread_create(&t, NULL, worker, c) != 0) {
		free(c->root), free(c->query), free(c);
		pthread_mutex_lock(&lock);
		if (gen == g)
			done_gen = (int)g;
		pthread_mutex_unlock(&lock);
		return;
	}
	pthread_detach(t);
}

void search_stop(void)
{
	pthread_mutex_lock(&lock);
	__atomic_add_fetch(&gen, 1, __ATOMIC_RELAXED);   /* (the thread sees it and stops; what it finds meanwhile isn't kept) */
	active = 0;
	for (int i = 0; i < nfound; i++)
		free(found[i]);
	nfound = 0;
	pthread_mutex_unlock(&lock);
}

int search_take(char ***out)
{
	pthread_mutex_lock(&lock);
	int n = nfound;
	*out = n ? found : NULL;
	if (n)
		found = NULL, nfound = cfound = 0;
	pthread_mutex_unlock(&lock);
	return n;
}

int search_running(void)
{
	pthread_mutex_lock(&lock);
	int r = active && done_gen != (int)gen;
	pthread_mutex_unlock(&lock);
	return r;
}
