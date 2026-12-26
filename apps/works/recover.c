/* The unsaved document's copy, while it's worked on (recover.h). Each program has a file in ~/.local/state/deskpad/recover
 * that it keeps locked, saying what document it has, and the copy beside it: one whose lock can be had is of a program
 * that's gone. */
#include "../../common/config.h"
#include "recover.h"
#include "ui.h"
#include "util.h"

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { EVERY = 20000 };                 /* (ms; one that takes long to write is written less often) */

static const char *prog, *ext, *path;
static const unsigned *note;
static int (*save)(const char *);
static long (*state)(void), kept;
static char dir[PATH_MAX - 300], base[PATH_MAX - 200];
static int lock = -1, offered = -1;      /* (offered: the lock of the one recover_look found) */
static char opened[PATH_MAX];            /* (that one, opened here: all there is of what's unsaved until there's a copy of our own) */
static pid_t writer;
static struct timespec began;
static long took;                       /* (ms, the last one) */

static int make_dir(void)
{
	const char *s = getenv("XDG_STATE_HOME"), *h = getenv("HOME");
	if (s && *s == '/')
		snprintf(dir, sizeof dir, "%.3000s/deskpad/recover", s);
	else if (h && *h)
		snprintf(dir, sizeof dir, "%.3000s/.local/state/deskpad/recover", h);
	else
		return -1;
	return config_make_dirs(dir, 0755, 0700);
}

static long since(const struct timespec *t)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (now.tv_sec - t->tv_sec) * 1000 + (now.tv_nsec - t->tv_nsec) / 1000000;
}

static void remove_copy(void)
{
	char p[PATH_MAX];
	static const char *const what[] = {"", ".new", ".doc"};
	if (lock < 0)
		return;
	for (int i = 0; i < 3; i++)
		snprintf(p, sizeof p, "%s%s%s", base, i < 2 ? ext : what[i], i < 2 ? what[i] : ""), (void)unlink(p);
	close(lock), lock = -1;
}

static void forget(const char *copy)
{
	char p[PATH_MAX];
	size_t l = strlen(copy), x = strlen(ext);
	(void)unlink(copy);
	snprintf(p, sizeof p, "%s.new", copy), (void)unlink(p);
	snprintf(p, sizeof p, "%.*s.doc", (int)(l > x ? l - x : 0), copy), (void)unlink(p);
}

static void let_go(void)
{
	if (offered >= 0)
		close(offered), offered = -1;
}

void recover_drop(const char *copy) { forget(copy), let_go(); }
void recover_opened(const char *copy) { snprintf(opened, sizeof opened, "%s", copy); }
static void drop_opened(void)
{
	if (*opened)
		recover_drop(opened);
	*opened = 0;
}

void recover_done(void)
{
	if (writer > 0)   /* (one being written: it's of no use now) */
		kill(writer, SIGKILL), waitpid(writer, NULL, 0), writer = 0;
	remove_copy();
	drop_opened();
	kept = 0;
}

static void reap(void *arg)   /* (the copy's writer done: how long it took; one that couldn't is tried again) */
{
	int st;
	if (writer > 0 && waitpid(writer, &st, WNOHANG) == writer) {
		writer = 0, took = since(&began);
		if (!WIFEXITED(st) || WEXITSTATUS(st))
			kept = 0;
		else
			drop_opened();
	}
	if (writer > 0)
		ui_timer(250, reap, arg);
}

static void write_copy(void)
{
	char p[PATH_MAX], t[PATH_MAX];
	if (lock < 0) {
		for (int i = 0; lock < 0 && i < 20; i++) {   /* (a name one that's gone doesn't have: the numbers come round again) */
			snprintf(base, sizeof base, "%s/%s-%ld", dir, prog, (long)getpid() + i * 10000000L);
			snprintf(p, sizeof p, "%s.doc", base);
			lock = open(p, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
		}
		if (lock < 0)
			return;
		(void)flock(lock, LOCK_EX | LOCK_NB);
	}
	int n = snprintf(p, sizeof p, "%u\n%s\n", note ? *note : 0, path);
	if (ftruncate(lock, 0) != 0 || pwrite(lock, p, (size_t)n, 0) != n)
		return;
	kept = state();
	clock_gettime(CLOCK_MONOTONIC, &began);
	if ((writer = fork()) != 0) {
		if (writer > 0)
			ui_timer_cancel(reap, NULL), ui_timer(250, reap, NULL);
		else
			writer = 0, kept = 0;
		return;
	}
	snprintf(p, sizeof p, "%s%s", base, ext), snprintf(t, sizeof t, "%s%s.new", base, ext);
	(void)umask(077);
	_exit(save(t) == 0 && rename(t, p) == 0 ? 0 : 1);
}

static void tick(void *arg)
{
	if (!writer && !state()) {
		if (lock >= 0)
			recover_done();
	} else if (!writer && state() != kept && (!took || since(&began) > took * 10))
		write_copy();
	ui_timer(EVERY, tick, arg);
}

void recover_start(const char *program, const char *e, int (*s)(const char *), long (*st)(void), const char *p, const unsigned *nt)
{
	prog = program, ext = e, save = s, state = st, path = p, note = nt;
	if (make_dir() == 0)
		ui_timer(EVERY, tick, NULL);
}

int recover_look(char *copy, size_t n, char *of, size_t m, unsigned *nt)
{
	char p[PATH_MAX], best[256] = "";
	time_t newest = 0;
	let_go();
	size_t l = strlen(prog);
	DIR *d = opendir(dir);
	for (struct dirent *e; d && (e = readdir(d));) {
		size_t k = strlen(e->d_name);
		struct stat st;
		if (strncmp(e->d_name, prog, l) || e->d_name[l] != '-' || k < 5 || k > 200 || strcmp(e->d_name + k - 4, ".doc"))
			continue;
		snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
		int fd = open(p, O_RDONLY | O_CLOEXEC);
		if (fd < 0)
			continue;
		if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
			close(fd);
			continue;
		}
		snprintf(p, sizeof p, "%s/%.*s%s", dir, (int)k - 4, e->d_name, ext);
		if (stat(p, &st) != 0)   /* (cut off before its first copy) */
			forget(p);
		else if (st.st_mtime >= newest) {
			newest = st.st_mtime, snprintf(best, sizeof best, "%.*s", (int)k - 4, e->d_name);
			int was = offered;
			offered = fd, fd = was;
		}
		if (fd >= 0)
			close(fd);
	}
	if (d)
		closedir(d);
	if (!*best)
		return 0;
	snprintf(copy, n, "%s/%s%s", dir, best, ext), snprintf(p, sizeof p, "%s/%s.doc", dir, best);
	FILE *f = fopen(p, "re");
	*of = 0, *nt = 0;
	if (f) {
		if (fscanf(f, "%u%*1[\n]", nt) == 1 && fgets(of, (int)m, f))
			of[strcspn(of, "\n")] = 0;
		fclose(f);
	}
	return 1;
}
