/* The users' pictures, each read by a process of its own while the login screen's already there: they're the users' files, and
 * one that's made to be slow, to fill the memory or to crash who reads it is that process's trouble, not everybody's. */
#define _GNU_SOURCE
#include "greeter.h"
#include "sys.h"
#include "ui.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#define FACE_PX 112        /* (twice what the chosen one's drawn at) */
#define FACE_LONG 1000     /* (its longer side at most, once that's its shorter) */
#define FACE_FILE (32 << 20)
#define FACE_SECS 4

static pid_t child;
static int from = -1;
static void (*tell)(Image *img);
static int32_t size[2];    /* (what's come of it: the sides, then the pixels) */
static uint8_t *px;
static size_t got;

static int write_whole(int fd, const void *p, size_t n)
{
	for (ssize_t k; n; p = (const char *)p + k, n -= (size_t)k)
		if ((k = write(fd, p, n)) <= 0)
			return -1;
	return 0;
}

static void read_one(char paths[][1100], int n, int fd)
{
	const struct rlimit secs = {FACE_SECS, FACE_SECS}, none = {0, 0};
	setrlimit(RLIMIT_CPU, &secs), setrlimit(RLIMIT_CORE, &none);
	int oom = open("/proc/self/oom_score_adj", O_WRONLY | O_CLOEXEC);
	if (oom >= 0)   /* (short of memory, it's the one that goes) */
		write_whole(oom, "1000", 4), close(oom);
	for (int i = 0; i < n; i++) {
		Image img;
		int w, h;
		FILE *f = *paths[i] ? sys_open_file(paths[i], FACE_FILE) : NULL;
		if (!f)
			continue;
		fclose(f);
		if (image_size(paths[i], &w, &h) != 0 || w > 8192 || h > 8192 || image_load(paths[i], &img) != 0)
			continue;
		int least = w < h ? w : h, most = w < h ? h : w;
		if (least > FACE_PX && (long)most * FACE_PX / least <= FACE_LONG) {
			Image small = {w * FACE_PX / least, h * FACE_PX / least, NULL};
			if ((small.px = image_shrink(&img, small.w, small.h)))
				img = small;
		}
		if (img.w > FACE_LONG || img.h > FACE_LONG)
			continue;
		int32_t s[2] = {img.w, img.h};
		if (write_whole(fd, s, sizeof s) == 0)
			write_whole(fd, img.px, (size_t)img.w * (size_t)img.h * 4);
		return;
	}
}

static void finish(int whole);
static void too_long(void *arg) { (void)arg; finish(0); }

static void finish(int whole)
{
	if (from < 0)
		return;
	ui_timer_cancel(too_long, NULL);
	ui_unwatch(from);
	close(from), from = -1;
	kill(child, SIGKILL);   /* (it's done, or it's had its time) */
	for (int i = 0; i < 50 && waitpid(child, NULL, WNOHANG) == 0; i++)   /* (one that's stuck in a drive isn't waited for) */
		usleep(2000);
	child = 0;
	Image img = {size[0], size[1], (uint32_t *)(void *)px};
	px = NULL;
	if (tell)
		tell(whole ? &img : NULL);
	free(img.px);
}

static void readable(void *arg)
{
	(void)arg;
	for (;;) {
		size_t all = px ? (size_t)size[0] * (size_t)size[1] * 4 : sizeof size;
		ssize_t k = read(from, (px ? px : (uint8_t *)size) + got, all - got);
		if (k < 0 && (errno == EAGAIN || errno == EINTR))
			return;
		if (k <= 0) {
			finish(0);
			return;
		}
		if ((got += (size_t)k) < all)
			continue;
		if (px) {
			finish(1);
			return;
		}
		got = 0;
		if (size[0] < 1 || size[1] < 1 || size[0] > FACE_LONG || size[1] > FACE_LONG ||
		    !(px = malloc((size_t)size[0] * (size_t)size[1] * 4))) {
			finish(0);
			return;
		}
	}
}

int face_read(char paths[][1100], int n, void (*done)(Image *img))
{
	int p[2];
	if (from >= 0 || pipe2(p, O_CLOEXEC) != 0)
		return -1;
	/* (forked, with LightDM's thread about: it only reads files and does sums, and leaves by _exit) */
	child = fork();
	if (child == 0) {
		signal(SIGPIPE, SIG_DFL);
		dup2(p[1], 3), closefrom(4);
		read_one(paths, n, 3);
		_exit(0);
	}
	close(p[1]);
	if (child < 0) {
		close(p[0]);
		return -1;
	}
	from = p[0], got = 0, tell = done;
	fcntl(from, F_SETFL, O_NONBLOCK);
	if (ui_watch(from, readable, NULL) < 0) {
		tell = NULL;
		finish(0);
		return -1;
	}
	ui_timer((FACE_SECS + 1) * 1000, too_long, NULL);
	return 0;
}

void face_stop(void)
{
	tell = NULL;
	finish(0);
}
