/* Device Connect and Device Disconnect (Control Panel > Sounds): a sound when a USB device is plugged in or taken
 * out, as Windows had. Heard from the kernel's own device events (a netlink socket anyone may listen on: no udev
 * library needed); a USB device's, not its interfaces' or the hubs' inside the computer. A device that comes and
 * goes at once (plugged in crooked, or starting over as something else) is heard once. */
#define _GNU_SOURCE
#include "notify.h"
#include "evsound.h"
#include "ui.h"

#include <linux/netlink.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define QUIET_MS 400   /* (one sound for events this close together) */

static int fd = -1;

static long long now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* "add@/devices/...\0ACTION=add\0SUBSYSTEM=usb\0DEVTYPE=usb_device\0...": a key's value, or NULL */
static const char *field(const char *buf, size_t n, const char *key)
{
	size_t kl = strlen(key);
	for (size_t i = 0; i < n; i += strlen(buf + i) + 1)
		if (!strncmp(buf + i, key, kl) && buf[i + kl] == '=')
			return buf + i + kl + 1;
	return NULL;
}

static void heard(void *arg)
{
	(void)arg;
	static long long last;
	char buf[8192];
	ssize_t n;
	while ((n = recv(fd, buf, sizeof buf - 1, MSG_DONTWAIT)) > 0) {
		buf[n] = 0;
		if (!strchr(buf, '@'))
			continue;   /* (udev's own messages: not the kernel's) */
		const char *action = field(buf, (size_t)n, "ACTION"), *sub = field(buf, (size_t)n, "SUBSYSTEM"),
		           *type = field(buf, (size_t)n, "DEVTYPE"), *path = field(buf, (size_t)n, "DEVPATH");
		if (!action || !sub || !type || !path || strcmp(sub, "usb") || strcmp(type, "usb_device"))
			continue;
		const char *base = strrchr(path, '/');
		if (base && !strncmp(base + 1, "usb", 3))
			continue;   /* (a root hub: the computer's own USB controller) */
		int add = !strcmp(action, "add"), gone = !strcmp(action, "remove");
		long long t = now_ms();
		if ((!add && !gone) || t - last < QUIET_MS)
			continue;
		last = t;
		sound_event(add ? "device_connect" : "device_disconnect");
	}
}

void devices_start(void)
{
	fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT);
	if (fd < 0)
		return;
	struct sockaddr_nl sa = {.nl_family = AF_NETLINK, .nl_groups = 1};   /* (1: the kernel's events) */
	if (bind(fd, (struct sockaddr *)&sa, sizeof sa) < 0) {
		close(fd);
		fd = -1;
		return;
	}
	ui_watch(fd, heard, NULL);
}
