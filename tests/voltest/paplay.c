/* paplay, pretend: a sound that lasts 0.6 s; "play FILE", then "end" or "cut", to the file $PLAYED */
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int fd;

static void cut(int sig)
{
	(void)sig;
	_exit(write(fd, "cut\n", 4) != 4);
}

int main(int argc, char **argv)
{
	char t[300];
	const char *f = strrchr(argv[argc - 1], '/');
	fd = open(getenv("PLAYED"), O_WRONLY | O_CREAT | O_APPEND, 0600);
	signal(SIGTERM, cut);
	int n = snprintf(t, sizeof t, "play %.200s\n", f ? f + 1 : "?");
	if (write(fd, t, (size_t)n) != n)
		return 1;
	usleep(600000);
	return write(fd, "end\n", 4) != 4;
}
