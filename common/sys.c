/* The system, as every program deals with it (sys.h). */
#define _GNU_SOURCE
#include "sys.h"
#include "i18n.h"
#include "qtlook.h"

#include <dirent.h>
#include <fcntl.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

int sys_spawn_in(char *const argv[], const char *dir, void (*ready)(void *arg), void *arg)
{
	qtlook_apply();
	pid_t p = fork();
	if (p == 0) {   /* (a double fork: nothing left to wait for, nothing inherited to wait on) */
		if (fork() == 0) {
			setsid();
			signal(SIGPIPE, SIG_DFL), signal(SIGCHLD, SIG_DFL);   /* (ignored here, maybe: not in what's started, nor in all it starts) */
			if (ready)
				ready(arg);
			if (dir && chdir(dir) != 0)
				_exit(126);
			execvp(argv[0], argv);
			_exit(127);
		}
		_exit(0);
	}
	if (p > 0)
		while (waitpid(p, NULL, 0) < 0 && errno == EINTR)
			;
	return p > 0 ? 0 : -1;
}

void sys_end(pid_t *p)
{
	if (*p <= 0)
		return;
	kill(*p, SIGTERM);
	for (int i = 0; i < 100; i++) {
		pid_t r = waitpid(*p, NULL, WNOHANG);
		if (r > 0 || (r < 0 && errno != EINTR)) {
			*p = 0;
			return;
		}
		usleep(10000);
	}
	kill(*p, SIGKILL);
	while (waitpid(*p, NULL, 0) < 0 && errno == EINTR)
		;
	*p = 0;
}

FILE *sys_open_file(const char *path, long long most)
{
	int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	struct stat st;
	if (fd < 0)
		return NULL;
	FILE *f = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size <= most ? fdopen(fd, "rb") : NULL;
	if (!f)
		close(fd);
	return f;
}

void sys_spawn(char *const argv[]) { sys_spawn_in(argv, NULL, NULL, NULL); }

void argv_free(char **argv)
{
	for (char **p = argv; p && *p; p++)
		free(*p);
	free(argv);
}

int sys_read_int(const char *path)
{
	FILE *f = fopen(path, "r");
	int v = -1;
	if (f) {
		if (fscanf(f, "%d", &v) != 1)
			v = -1;
		fclose(f);
	}
	return v;
}

const char *uevent_field(const char *buf, size_t n, const char *key)
{
	size_t kl = strlen(key);
	for (size_t i = 0; i < n; i += strlen(buf + i) + 1)
		if (!strncmp(buf + i, key, kl) && buf[i + kl] == '=')
			return buf + i + kl + 1;
	return NULL;
}

void mount_unescape(const char *in, char *out, size_t n)
{
	size_t o = 0;
	for (size_t i = 0; in[i] && o + 1 < n; i++) {
		if (in[i] == '\\' && in[i + 1] >= '0' && in[i + 1] <= '7' &&
		    in[i + 2] >= '0' && in[i + 2] <= '7' && in[i + 3] >= '0' && in[i + 3] <= '7') {
			out[o++] = (char)(((in[i + 1] - '0') << 6) | ((in[i + 2] - '0') << 3) | (in[i + 3] - '0'));
			i += 3;
		} else
			out[o++] = in[i];
	}
	out[o] = 0;
}

void disk_name(const char *dev, const char *dir, char *out, size_t n)
{
	char label[256] = "", want[PATH_MAX], got[PATH_MAX], p[PATH_MAX];
	DIR *d = realpath(dev, want) ? opendir("/dev/disk/by-label") : NULL;
	struct dirent *e;
	while (d && (e = readdir(d)))
		if (e->d_name[0] != '.' && snprintf(p, sizeof p, "/dev/disk/by-label/%s", e->d_name) < (int)sizeof p &&
		    realpath(p, got) && !strcmp(got, want)) {
			snprintf(label, sizeof label, "%s", e->d_name);
			char *o = label;   /* (udev's \x20 for a space) */
			for (char *s = label; *s; s++)
				if (s[0] == '\\' && s[1] == 'x' && s[2] && s[3]) {
					char hex[3] = {s[2], s[3], 0};
					*o++ = (char)strtol(hex, NULL, 16);
					s += 3;
				} else
					*o++ = *s;
			*o = 0;
		}
	if (d)
		closedir(d);
	const char *base = strrchr(dir, '/');
	const char *nm = *label ? label : !strcmp(dir, "/") ? _("File System") : base ? base + 1 : dir;
	snprintf(out, n, "%s (%s)", nm, dir);
}
