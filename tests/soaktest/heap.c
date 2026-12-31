/* How much memory a program has in use, as malloc counts it (preloaded): to the byte, not the pages it happens to hold. A thread
 * of its own answers whoever asks, on an abstract socket called soak.PID; only in programs of Deskpad's. */
#define _GNU_SOURCE
#include <errno.h>
#include <malloc.h>
#include <pthread.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static void *answer(void *arg)
{
	int fd = (int)(long)arg;
	for (;;) {
		char q[8], a[64];
		struct sockaddr_un who;
		socklen_t n = sizeof who;
		if (recvfrom(fd, q, sizeof q, 0, (struct sockaddr *)&who, &n) < 0) {
			if (errno == EINTR)
				continue;
			return NULL;
		}
		struct mallinfo2 m = mallinfo2();
		int l = snprintf(a, sizeof a, "%zu", m.uordblks + m.hblkhd);
		sendto(fd, a, (size_t)l, MSG_NOSIGNAL, (struct sockaddr *)&who, n);
	}
}

__attribute__((constructor)) static void begin(void)
{
	if (strncmp(program_invocation_short_name, "deskpad", 7))
		return;
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0), n = snprintf(a.sun_path + 1, sizeof a.sun_path - 1, "soak.%d", (int)getpid());
	if (fd < 0 || bind(fd, (struct sockaddr *)&a, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + (size_t)n)) != 0)
		return;
	sigset_t all, was;
	pthread_t t;
	sigfillset(&all), pthread_sigmask(SIG_BLOCK, &all, &was);
	if (!pthread_create(&t, NULL, answer, (void *)(long)fd))
		pthread_detach(t);
	pthread_sigmask(SIG_SETMASK, &was, NULL);
}
