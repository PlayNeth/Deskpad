/* Airplane mode: every radio off (Wi-Fi, Bluetooth, mobile broadband...) through the kernel's /dev/rfkill, as
 * phones and Windows 10 have it, from the network's and Bluetooth's tray menus. Its state is read from there too
 * (a radio's switch: soft, set by software; hard, a key or a switch on the computer), so a key that does the same
 * is followed. Where /dev/rfkill can't be written (no session access to it), NetworkManager's Wi-Fi and mobile
 * broadband and BlueZ's adapter are turned off instead. $DESKPAD_RFKILL: another device to use (testing). */
#define _GNU_SOURCE
#include "conn.h"
#include "net.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/rfkill.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_RADIOS 32

static struct {
	uint32_t idx;
	int type, soft, hard;
} radios[MAX_RADIOS];
static int nradios, fd = -1;
static int fallback_on;
static const char *dev_path(void)
{
	const char *p = getenv("DESKPAD_RFKILL");
	return p && *p ? p : "/dev/rfkill";
}   /* (airplane mode through NetworkManager and BlueZ: /dev/rfkill couldn't be written) */

/* the kernel's events: one per radio when opened (op ADD), then each change; 8 bytes or more (newer kernels add
   fields at the end) */
static void radio_event(const struct rfkill_event *e)
{
	int i;
	for (i = 0; i < nradios && radios[i].idx != e->idx; i++)
		;
	if (e->op == RFKILL_OP_DEL) {
		if (i < nradios)
			radios[i] = radios[--nradios];
		return;
	}
	if (i == nradios) {
		if (nradios == MAX_RADIOS)
			return;
		nradios++;
	}
	radios[i].idx = e->idx, radios[i].type = e->type, radios[i].soft = e->soft, radios[i].hard = e->hard;
}

static void readable(void *arg)
{
	(void)arg;
	unsigned char buf[64];
	ssize_t n;
	int changed = 0;
	while ((n = read(fd, buf, sizeof buf)) >= (ssize_t)RFKILL_EVENT_SIZE_V1) {
		struct rfkill_event e;
		memcpy(&e, buf, sizeof e < (size_t)n ? sizeof e : (size_t)n);
		radio_event(&e);
		changed = 1;
	}
	if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
		ui_unwatch(fd);
		close(fd);
		fd = -1;
	}
	if (changed) {
		net_refresh();   /* (the tooltip: read again, then drawn) */
		tray_changed(TRAY_BT);
	}
}

void rfkill_start(void)
{
	if (fd >= 0)
		return;
	fd = open(dev_path(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return;
	readable(NULL);   /* (the radios there now) */
	if (fd >= 0)
		ui_watch(fd, readable, NULL);
}

int airplane_mode(void)
{
	if (fallback_on)
		return 1;
	int any = 0;
	for (int i = 0; i < nradios; i++) {
		if (!radios[i].soft && !radios[i].hard)
			return 0;   /* (a radio that's on) */
		any = 1;
	}
	return any;
}

int airplane_possible(void)
{
	return nradios > 0 || fallback_on;
}

void airplane_set(int on)
{
	struct rfkill_event e;
	memset(&e, 0, sizeof e);
	e.type = RFKILL_TYPE_ALL;
	e.op = RFKILL_OP_CHANGE_ALL;
	e.soft = (uint8_t)(on != 0);
	int w = open(dev_path(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
	if (w >= 0 && write(w, &e, RFKILL_EVENT_SIZE_V1) == RFKILL_EVENT_SIZE_V1) {
		close(w);
		fallback_on = 0;
		return;
	}
	if (w >= 0)
		close(w);
	/* (not allowed: NetworkManager's radios and the Bluetooth adapter, through them) */
	fallback_on = on;
	net_set_radios(!on);
	bt_set_power(!on);
	tray_changed(TRAY_NET);
	tray_changed(TRAY_BT);
}
