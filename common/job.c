/* A program run in the background, its output read as it comes: the tools the archiver and the security center
 * leave their work to. */
#define _GNU_SOURCE
#include "job.h"
#include "ui.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define TAIL 8192   /* (kept of what a tool said, when not all of it is wanted: enough to say what went wrong) */

struct Job {
	pid_t pid;
	int fd, capture, cancelled, warn_ok, status;
	char *out;
	size_t n, cap;
	char line[1024];
	size_t ll;
	void (*on_line)(const char *line, void *arg);
	JobDone done;
	void *arg;
};

static void keep(Job *j, const char *s, size_t n)
{
	if (!j->capture && j->n + n > TAIL) {   /* (the newest half kept) */
		size_t drop = j->n + n - TAIL / 2;
		if (drop >= j->n)
			j->n = 0;
		else {
			memmove(j->out, j->out + drop, j->n - drop);
			j->n -= drop;
		}
		if (n > TAIL / 2)
			s += n - TAIL / 2, n = TAIL / 2;
	}
	if (j->n + n + 1 > j->cap) {
		size_t c = j->cap ? j->cap * 2 : 4096;
		while (c < j->n + n + 1)
			c *= 2;
		char *no = realloc(j->out, c);
		if (!no)
			return;
		j->out = no, j->cap = c;
	}
	memcpy(j->out + j->n, s, n);
	j->n += n;
	j->out[j->n] = 0;
}

static void finish(Job *j)
{
	ui_unwatch(j->fd);
	close(j->fd);
	int status = 0;
	while (waitpid(j->pid, &status, 0) < 0 && errno == EINTR)
		;
	/* (7-Zip ends with 1 for warnings: a file in use skipped, say) */
	j->status = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	int ok = !j->cancelled && j->status >= 0 && j->status <= j->warn_ok;
	j->done(ok, j->out ? j->out : "", j->arg);   /* (it may still ask whether this one was cancelled) */
	free(j->out);
	free(j);
}

static void readable(void *arg)
{
	Job *j = arg;
	char buf[16384];
	for (;;) {
		ssize_t r = read(j->fd, buf, sizeof buf);
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			return;
		if (r <= 0) {
			finish(j);
			return;
		}
		keep(j, buf, (size_t)r);
		for (ssize_t i = 0; j->on_line && i < r; i++) {
			if (buf[i] == '\n' || buf[i] == '\r') {
				j->line[j->ll] = 0;
				if (j->ll)
					j->on_line(j->line, j->arg);
				j->ll = 0;
			} else if (j->ll < sizeof j->line - 1)
				j->line[j->ll++] = buf[i];
		}
	}
}

Job *job_run(char **argv, const char *cwd, const char *out_path, int capture,
             void (*on_line)(const char *line, void *arg), JobDone done, void *arg)
{
	Job *j = argv ? calloc(1, sizeof *j) : NULL;
	if (j)
		j->warn_ok = strstr(argv[0], "7z") != NULL;
	int p[2] = {-1, -1}, ofd = -1;
	if (!j || pipe2(p, O_CLOEXEC) != 0 ||
	    (out_path && (ofd = open(out_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666)) < 0))
		goto fail;
	j->pid = fork();
	if (j->pid < 0)
		goto fail;
	if (j->pid == 0) {
		setpgid(0, 0);   /* (its own group: Cancel stops what it started too) */
		signal(SIGPIPE, SIG_DFL);   /* (ignored here; it's what ends a tool nobody listens to any more) */
		int nul = open("/dev/null", O_RDONLY);
		if (nul >= 0) {
			dup2(nul, 0);
			if (nul > 2)
				close(nul);
		}
		dup2(out_path ? ofd : p[1], 1);
		dup2(p[1], 2);
		/* (the tools' own words, to tell what went wrong; names in UTF-8) */
		setenv("LC_ALL", "C.UTF-8", 1);
		setenv("LANGUAGE", "C", 1);
		if (cwd && chdir(cwd) != 0)
			_exit(126);
		execvp(argv[0], argv);
		fprintf(stderr, "%s: %s\n", argv[0], strerror(errno));
		_exit(127);
	}
	setpgid(j->pid, j->pid);
	close(p[1]);
	if (ofd >= 0)
		close(ofd);
	argv_free(argv);
	fcntl(p[0], F_SETFL, fcntl(p[0], F_GETFL) | O_NONBLOCK);
	j->fd = p[0], j->capture = capture, j->on_line = on_line, j->done = done, j->arg = arg;
	if (ui_watch(j->fd, readable, j) != 0) {   /* (not heard: it'd never be done; stopped instead) */
		kill(-j->pid, SIGTERM);
		while (waitpid(j->pid, NULL, 0) < 0 && errno == EINTR)
			;
		close(p[0]);
		free(j);
		return NULL;
	}
	return j;
fail:
	if (p[0] >= 0)
		close(p[0]), close(p[1]);
	if (ofd >= 0)
		close(ofd);
	free(j);
	argv_free(argv);
	return NULL;
}

/* waits here for it to end (its done() called), up to ms: for what can't go on without its result */
void job_wait(Job **pj, int ms)
{
	Job *j = *pj;
	struct timespec t0, t;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	while (j && *pj == j) {
		clock_gettime(CLOCK_MONOTONIC, &t);
		long left = ms - ((t.tv_sec - t0.tv_sec) * 1000 + (t.tv_nsec - t0.tv_nsec) / 1000000);
		if (left <= 0)
			return;
		struct pollfd p = {.fd = j->fd, .events = POLLIN};
		if (poll(&p, 1, (int)left) > 0)
			readable(j);
	}
}

static void reaped(void *arg)
{
	Job *j = arg;
	int status = 0;
	pid_t r = waitpid(j->pid, &status, WNOHANG);
	if (r == 0 || (r < 0 && errno == EINTR)) {
		ui_timer(200, reaped, j);
		return;
	}
	j->status = r > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	j->done(0, j->out ? j->out : "", j->arg);
	free(j->out);
	free(j);
}

void job_cancel(Job *j)
{
	if (!j || j->cancelled)
		return;
	j->cancelled = 1;
	if (kill(-j->pid, SIGTERM) == 0 || errno != EPERM)
		return;
	/* root's by now (pkexec), and not ours to signal: its output is closed instead, which ends it at its next
	   line, and its end is looked for now and then */
	ui_unwatch(j->fd);
	close(j->fd);
	j->fd = -1;
	ui_timer(200, reaped, j);
}

int job_cancelled(const Job *j)
{
	return j && j->cancelled;
}

int job_status(const Job *j)
{
	return j ? j->status : -1;
}

void argv_free(char **argv)
{
	for (char **p = argv; p && *p; p++)
		free(*p);
	free(argv);
}
