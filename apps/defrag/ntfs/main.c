/* deskpad-udefrag: an NTFS volume that isn't mounted, defragmented or optimized (Disk Defragmenter runs it, through
 * deskpad-defrag-helper).
 *
 *   deskpad-udefrag analyze|defrag|quick|full|mft DEVICE
 *
 * The work is UltraDefrag's, in udefrag/, zenwinx/, wincalls/ and include/ (see README there: whose it is, and what was
 * changed); this is Deskpad's own front of it. What it says, a line at a time: "P PERCENT FRAGMENTED FILES" as it goes and
 * "D FRAGMENTED FILES" at the end. It ends with 0 only when all of it was done; 1 it failed, 2 it's used wrongly, 3 the
 * volume isn't to be touched (not NTFS, in use, hibernated, or with errors), 4 it was stopped: by Ctrl+C, by being told to
 * end or by nobody listening any more, and always between two moves; 5 none of what had to be moved could be: there's too
 * little free space in one piece. */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "compiler.h"
#include "zenwinx.h"
#include "udefrag.h"
#include "sound.h"

#define LETTER 'V'   /* (the engine knows volumes by a letter; which one doesn't matter) */

/* what the engine asks of its front */
utf_t *volumes[128];
int trace, do_nothing;
int ntfs_move_failed;   /* (wincalls/ntfs-3g.c: something couldn't be read or written. Nothing more is moved then) */

static volatile sig_atomic_t stop;
static double shown = -1;

void stop_there(int code, const char *file, int line)
{
	fprintf(stderr, "deskpad-udefrag: it can't go on (%s, line %d)\n", file, line);
	exit(code ? code : 1);
}

void display_error(char *text)
{
	fprintf(stderr, "deskpad-udefrag: %s\n", text);
}

static void on_signal(int sig)
{
	(void)sig;
	stop = 1;
}

/* (asked before every move; what's listening may be gone long before there's a line to say) */
static int stopped(void *p)
{
	struct pollfd out = {.fd = STDOUT_FILENO};
	(void)p;
	if (!stop && poll(&out, 1, 0) > 0 && out.revents & (POLLERR | POLLNVAL))
		stop = 1;
	return stop || ntfs_move_failed;
}

static void say(const char *line)
{
	if (fputs(line, stdout) == EOF || fflush(stdout) == EOF)
		stop = 1;   /* (nobody's listening) */
}

static void progress(udefrag_progress_info *pi, void *p)
{
	char line[128];
	(void)p;
	if (pi->completion_status || pi->percentage < shown + 0.1)   /* (some thousand lines at most) */
		return;
	shown = pi->percentage;
	snprintf(line, sizeof line, "P %.1f %lu %lu\n", pi->percentage > 100 ? 100.0 : pi->percentage, pi->fragmented, pi->files);
	say(line);
}

static udefrag_progress_info at_end;

static void progress_and_end(udefrag_progress_info *pi, void *p)
{
	at_end = *pi;
	progress(pi, p);
}

/* the device open for the whole time, exclusively when it's a real one: nothing can mount it meanwhile. -1: said why */
static int take(const char *path)
{
	struct stat st;
	char boot[512];
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd >= 0 && fstat(fd, &st) == 0 && S_ISBLK(st.st_mode)) {
		close(fd);
		fd = open(path, O_RDONLY | O_CLOEXEC | O_EXCL);
	}
	if (fd < 0)
		fprintf(stderr, "deskpad-udefrag: %s: %s\n", path, errno == EBUSY ? "it's in use" : strerror(errno));
	else if (ntfs_mounted_device(path))
		fprintf(stderr, "deskpad-udefrag: %s: it's mounted\n", path);
	else if (pread(fd, boot, sizeof boot, 0) != sizeof boot || memcmp(boot + 3, "NTFS    ", 8))
		fprintf(stderr, "deskpad-udefrag: %s: not an NTFS volume\n", path);
	else
		return fd;
	if (fd >= 0)
		close(fd);
	return -1;
}

int main(int argc, char **argv)
{
	static const struct { const char *name; udefrag_job_type job; } modes[] = {
		{"analyze", ANALYSIS_JOB}, {"defrag", DEFRAGMENTATION_JOB}, {"quick", QUICK_OPTIMIZATION_JOB},
		{"full", FULL_OPTIMIZATION_JOB}, {"mft", MFT_OPTIMIZATION_JOB}};
	int m = 0, n = (int)(sizeof modes / sizeof *modes);
	while (argc == 3 && m < n && strcmp(argv[1], modes[m].name))
		m++;
	if (argc != 3 || m == n)
		return fprintf(stderr, "usage: deskpad-udefrag analyze|defrag|quick|full|mft DEVICE\n"), 2;

	struct sigaction sa;
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = on_signal;
	sigaction(SIGINT, &sa, NULL), sigaction(SIGTERM, &sa, NULL), sigaction(SIGHUP, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);

	int fd = take(argv[2]);
	if (fd < 0)
		return 3;
	initwincalls();
	if (winx_init_library() < 0)
		return fprintf(stderr, "deskpad-udefrag: no memory\n"), 1;
	volumes[LETTER] = argv[2];
	/* (looked at first, for reading only: opened for writing, a volume has its log emptied, even one that's refused after) */
	do_nothing = 1;
	HANDLE v = open_volume(LETTER);
	int code = 3, good = v && udefrag_validate_volume(LETTER, FALSE) >= 0 ? volume_sound(v, stopped) : 0;
	if (good < 0)
		code = good == -1 ? 1 : 4, good = 0;
	if (good && modes[m].job != ANALYSIS_JOB) {
		close_volume(v);
		do_nothing = 0;
		v = open_volume(LETTER);
	}
	if (code == 1)
		fprintf(stderr, "deskpad-udefrag: no memory\n");
	else if (!good && code == 3)
		fprintf(stderr, "deskpad-udefrag: %s: it can't be used as it is: it has errors, or it can't be read\n", argv[2]);
	else if (good && !v)
		fprintf(stderr, "deskpad-udefrag: %s: it can't be used as it is: Windows left it hibernated, or it has errors\n", argv[2]);
	else if (good) {
		/* (Full Optimize goes on till there's nothing left to put together: once over, some files are left in pieces) */
		int flags = modes[m].job == FULL_OPTIMIZATION_JOB ? UD_JOB_REPEAT : 0;
		int r = udefrag_start_job(LETTER, modes[m].job, flags, 0, progress_and_end, NULL, stopped, NULL);
		code = ntfs_move_failed ? 1 : stop ? 4 : r == UDEFRAG_NOTHING_MOVED ? 5 : r < 0 ? 1 : 0;
		if (code == 1 || code == 5)
			fprintf(stderr, "deskpad-udefrag: %s\n",
			        ntfs_move_failed ? "a file couldn't be moved: check the volume for errors in Windows"
			        : code == 5      ? "nothing could be moved: there's too little free space in one piece"
			                         : udefrag_get_error_description(r));
	}
	if (v && close_volume(v) != 0 && code != 1) {
		fprintf(stderr, "deskpad-udefrag: %s: the last of it couldn't be written\n", argv[2]);
		code = 1;
	}
	if (!do_nothing && v) {   /* (as it is on the disk now: can it be opened again?) */
		int synced = fsync(fd) == 0;
		do_nothing = 1;
		v = open_volume(LETTER);
		if (!v || !synced) {
			fprintf(stderr, "deskpad-udefrag: %s: the disk doesn't work as it should: check it for errors in Windows\n", argv[2]);
			code = 1;
		}
		if (v)
			close_volume(v);
	}
	close(fd);
	endwincalls();
	winx_unload_library();
	if (code == 0) {
		char line[96];
		snprintf(line, sizeof line, "D %lu %lu\n", at_end.fragmented, at_end.files);
		say(line);
	}
	return code;
}
