/* The system, as every program deals with it (sys.h). */
#define _GNU_SOURCE
#include "sys.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

void sys_spawn(char *const argv[])
{
	pid_t p = fork();
	if (p == 0) {   /* (a double fork: nothing left to wait for, nothing inherited to wait on) */
		if (fork() == 0) {
			setsid();
			execvp(argv[0], argv);
			_exit(127);
		}
		_exit(0);
	}
	if (p > 0)
		while (waitpid(p, NULL, 0) < 0 && errno == EINTR)
			;
}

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
