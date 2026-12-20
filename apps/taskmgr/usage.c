/* What each process takes beyond the processor and memory, for the Applications tab: its network traffic and its
 * share of the graphics card. Linux keeps no count of the bytes a process sends and receives (Windows does), but it
 * keeps one for each TCP connection (what ss -ti shows, from sock_diag: anyone may ask), and a connection is the
 * process's whose descriptors hold it (/proc/<pid>/fd: only the user's own can be read). UDP isn't counted (QUIC,
 * calls, games): the kernel keeps no bytes for it. The graphics card's share comes from the DRM clients' fdinfo,
 * read with the engines' (engines.c), which hands each client's time to its process here. */
#define _GNU_SOURCE
#include "taskmgr.h"

#include <linux/inet_diag.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <linux/sock_diag.h>
#include <linux/tcp.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* ---------- the connections' counts, by socket inode ---------- */

typedef struct {
	unsigned long ino;
	uint64_t bytes, was;   /* (sent + received now, and at the last sample) */
	int seen;              /* (0 gone, 1 there, 2 counted toward a process this time) */
} Sock;

static Sock *socks;
static int nsocks, csocks, first_dump = 1;

static int by_ino(const void *a, const void *b)
{
	unsigned long x = ((const Sock *)a)->ino, y = ((const Sock *)b)->ino;
	return (x > y) - (x < y);
}

static Sock *sock_find(unsigned long ino)
{
	Sock key = {.ino = ino};
	return nsocks ? bsearch(&key, socks, (size_t)nsocks, sizeof *socks, by_ino) : NULL;
}

static void sock_note(unsigned long ino, uint64_t bytes, Sock **add, int *nadd, int *cadd)
{
	Sock *k = sock_find(ino);
	if (k) {
		k->bytes = bytes, k->seen = 1;
		return;
	}
	if (*nadd == *cadd) {
		int c = *cadd ? *cadd * 2 : 64;
		Sock *g = realloc(*add, (size_t)c * sizeof *g);
		if (!g)
			return;
		*add = g, *cadd = c;
	}
	/* (new since the last sample: what it's carried so far is this time's; at the very first, it's the base) */
	(*add)[(*nadd)++] = (Sock){.ino = ino, .bytes = bytes, .was = first_dump ? bytes : 0, .seen = 1};
}

/* every TCP connection of one family, with its counts: 0 when the kernel answered */
static int dump(int family, Sock **add, int *nadd, int *cadd)
{
	int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC, NETLINK_SOCK_DIAG);
	if (fd < 0)
		return -1;
	struct {
		struct nlmsghdr nh;
		struct inet_diag_req_v2 r;
	} req = {0};
	req.nh.nlmsg_len = sizeof req;
	req.nh.nlmsg_type = SOCK_DIAG_BY_FAMILY;
	req.nh.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
	req.r.sdiag_family = (unsigned char)family;
	req.r.sdiag_protocol = IPPROTO_TCP;
	req.r.idiag_states = ~0u & ~(1u << 10);   /* (all but listening ones: they carry nothing) */
	req.r.idiag_ext = 1 << (INET_DIAG_INFO - 1);
	struct sockaddr_nl sa = {.nl_family = AF_NETLINK};
	if (sendto(fd, &req, sizeof req, 0, (struct sockaddr *)&sa, sizeof sa) < 0) {
		close(fd);
		return -1;
	}
	static char buf[32768] __attribute__((aligned(8)));
	int done = 0, ok = -1;
	while (!done) {
		ssize_t n = recv(fd, buf, sizeof buf, 0);
		if (n <= 0)
			break;
		for (struct nlmsghdr *h = (struct nlmsghdr *)buf; NLMSG_OK(h, (unsigned)n); h = NLMSG_NEXT(h, n)) {
			if (h->nlmsg_type == NLMSG_DONE) {
				done = 1, ok = 0;
				break;
			}
			if (h->nlmsg_type == NLMSG_ERROR) {
				done = 1;
				break;
			}
			if (h->nlmsg_len < NLMSG_LENGTH(sizeof(struct inet_diag_msg)))
				continue;
			struct inet_diag_msg *m = NLMSG_DATA(h);
			if (!m->idiag_inode)
				continue;   /* (one closing, no longer any process's) */
			int len = (int)(h->nlmsg_len - NLMSG_LENGTH(sizeof *m));
			for (struct rtattr *a = (struct rtattr *)(m + 1); RTA_OK(a, len); a = RTA_NEXT(a, len))
				if (a->rta_type == INET_DIAG_INFO) {
					struct tcp_info ti = {0};   /* (an older kernel's is shorter: the rest stays 0) */
					size_t have = (size_t)RTA_PAYLOAD(a), got = have < sizeof ti ? have : sizeof ti;
					memcpy(&ti, RTA_DATA(a), got);
					sock_note(m->idiag_inode, ti.tcpi_bytes_acked + ti.tcpi_bytes_received, add, nadd, cadd);
				}
		}
	}
	close(fd);
	return ok;
}

/* ---------- each process's ---------- */

typedef struct {
	pid_t pid;
	uint64_t net;   /* bytes this time */
	double gpu;     /* % (-1: none known) */
} Use;

static Use *uses;
static int nuses, cuses;
static int net_ok;

static Use *use_of(pid_t pid)
{
	for (int i = nuses - 1; i >= 0 && i >= nuses - 4; i--)   /* (one process's descriptors come together) */
		if (uses[i].pid == pid)
			return &uses[i];
	for (int i = 0; i < nuses; i++)
		if (uses[i].pid == pid)
			return &uses[i];
	if (nuses == cuses) {
		int c = cuses ? cuses * 2 : 64;
		Use *g = realloc(uses, (size_t)c * sizeof *g);
		if (!g)
			return NULL;
		uses = g, cuses = c;
	}
	uses[nuses] = (Use){.pid = pid, .gpu = -1};
	return &uses[nuses++];
}

void usage_begin(void)
{
	nuses = 0;
	for (int i = 0; i < nsocks; i++)
		socks[i].seen = 0;
	Sock *add = NULL;
	int nadd = 0, cadd = 0;
	net_ok = dump(AF_INET, &add, &nadd, &cadd) == 0;
	net_ok = (dump(AF_INET6, &add, &nadd, &cadd) == 0) || net_ok;
	int w = 0;   /* (closed ones forgotten, new ones in, in order) */
	for (int i = 0; i < nsocks; i++)
		if (socks[i].seen)
			socks[w++] = socks[i];
	nsocks = w;
	if (nadd) {
		if (nsocks + nadd > csocks) {
			Sock *g = realloc(socks, (size_t)(nsocks + nadd) * sizeof *g);
			if (g)
				socks = g, csocks = nsocks + nadd;
			else
				nadd = 0;
		}
		if (nadd)
			memcpy(socks + nsocks, add, (size_t)nadd * sizeof *add);
		nsocks += nadd;
		qsort(socks, (size_t)nsocks, sizeof *socks, by_ino);
	}
	free(add);
	first_dump = 0;
}

void usage_socket(pid_t pid, unsigned long ino)
{
	Sock *k = sock_find(ino);
	if (!k || k->seen != 1)
		return;   /* (not TCP, or counted already: shared by a parent and its child, it goes to the first) */
	k->seen = 2;
	Use *u = use_of(pid);
	if (u)
		u->net += k->bytes >= k->was ? k->bytes - k->was : 0;
}

void usage_gpu(pid_t pid, double pct)
{
	Use *u = use_of(pid);
	if (u && pct > u->gpu)
		u->gpu = pct > 100 ? 100 : pct;
}

void usage_end(void)
{
	for (int i = 0; i < nsocks; i++)
		socks[i].was = socks[i].bytes;
}

int usage_net_known(void)
{
	return net_ok;
}

void usage_get(pid_t pid, uint64_t *net, double *gpu)
{
	*net = 0, *gpu = -1;
	for (int i = 0; i < nuses; i++)
		if (uses[i].pid == pid) {
			*net = uses[i].net, *gpu = uses[i].gpu;
			return;
		}
}
