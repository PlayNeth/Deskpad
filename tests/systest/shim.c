/* Loaded into the Control Panel (LD_PRELOAD): the computer and its network are what the folder SYSTEST_ROOT says, not this
 * machine's: its /proc, /sys and /etc, the adapters' addresses (its file "addresses", "wlan0 192.168.0.5" a line) and the
 * wireless network's name ("ssid"). */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <linux/wireless.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *at(const char *p, char *out, size_t n)
{
	static const char *const ours[] = {"/proc/net/route", "/sys/class/net/", "/etc/resolv.conf", "/run/systemd/resolve/"};
	for (size_t i = 0; i < sizeof ours / sizeof *ours; i++)
		if (!strncmp(p, ours[i], strlen(ours[i]))) {
			snprintf(out, n, "%s%s", getenv("SYSTEST_ROOT"), p);
			return out;
		}
	return p;
}

FILE *fopen(const char *p, const char *how)
{
	static FILE *(*real)(const char *, const char *);
	char b[600];
	if (!real)
		real = (FILE *(*)(const char *, const char *))dlsym(RTLD_NEXT, "fopen");
	return real(at(p, b, sizeof b), how);
}

FILE *fopen64(const char *p, const char *how) { return fopen(p, how); }

int access(const char *p, int how)
{
	static int (*real)(const char *, int);
	char b[600];
	if (!real)
		real = (int (*)(const char *, int))dlsym(RTLD_NEXT, "access");
	return real(at(p, b, sizeof b), how);
}

static FILE *ours(const char *name)
{
	char p[600];
	snprintf(p, sizeof p, "%s/%s", getenv("SYSTEST_ROOT"), name);
	return fopen(p, "r");
}

int ioctl(int fd, unsigned long what, ...)
{
	static int (*real)(int, unsigned long, void *);
	va_list a;
	va_start(a, what);
	void *arg = va_arg(a, void *);
	va_end(a);
	if (!real)
		real = (int (*)(int, unsigned long, void *))dlsym(RTLD_NEXT, "ioctl");
	if (what != SIOCGIWESSID)
		return real(fd, what, arg);
	struct iwreq *rq = arg;
	FILE *f = ours("ssid");
	if (!f) {
		errno = EOPNOTSUPP;
		return -1;
	}
	rq->u.essid.length = (unsigned short)fread(rq->u.essid.pointer, 1, 32, f);
	fclose(f);
	return 0;
}

struct one { struct ifaddrs a; char name[IF_NAMESIZE]; struct sockaddr_storage to; };

int getifaddrs(struct ifaddrs **out)
{
	char l[200], name[64], ip[100];
	FILE *f = ours("addresses");
	*out = NULL;
	while (f && fgets(l, sizeof l, f)) {
		struct one *o = calloc(1, sizeof *o);
		if (sscanf(l, "%63s %99s", name, ip) != 2)
			continue;
		snprintf(o->name, sizeof o->name, "%.15s", name);
		o->a.ifa_name = o->name;
		o->a.ifa_flags = IFF_UP | (strcmp(name, "lo") ? 0 : IFF_LOOPBACK);
		o->a.ifa_addr = (struct sockaddr *)&o->to;
		o->to.ss_family = strchr(ip, ':') ? AF_INET6 : AF_INET;
		if (o->to.ss_family == AF_INET6)
			inet_pton(AF_INET6, ip, &((struct sockaddr_in6 *)&o->to)->sin6_addr);
		else
			inet_pton(AF_INET, ip, &((struct sockaddr_in *)&o->to)->sin_addr);
		struct ifaddrs **end = out;   /* (in the file's order) */
		while (*end)
			end = &(*end)->ifa_next;
		*end = &o->a;
	}
	if (f)
		fclose(f);
	return 0;
}

void freeifaddrs(struct ifaddrs *a)
{
	while (a) {
		struct ifaddrs *next = a->ifa_next;
		free(a);
		a = next;
	}
}
