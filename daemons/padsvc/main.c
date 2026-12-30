/* deskpad-pads: the controller service (ported from XControl's). For every DualShock 4 and DualSense:
 *   - a virtual Xbox 360 controller for games (uinput), with the buttons where the layout puts them, the
 *     touchpad's gestures, gyro aiming (as a mouse or the right stick), and rumble passed back;
 *   - the real controller hidden from games (its device files taken from the user through
 *     deskpad-controller-hide: SDL, Wine and Steam read the raw device past any grab), so they don't see two;
 *   - the DualSense's adaptive triggers, and a Bluetooth DualShock 4's report rate (through hidraw).
 * Layouts per game: the one for the program in front is used. The light bar and player lights are
 * Deskpad's own (common/pads.c), as before.
 *
 * What's hidden is given back when it ends, however it ends: a second process waits for that (give_back).
 *
 * Deskpad starts it when it's turned on (Control Panel > Game Controllers > Advanced). SIGHUP: the settings
 * again; SIGUSR1: calibrate the gyros now. It says what it's doing in $XDG_RUNTIME_DIR/deskpad-pads.state. */
#define _GNU_SOURCE
#include "svc.h"
#include "config.h"
#include "util.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <limits.h>
#include <linux/uinput.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef DESKPAD_LIBDIR
#define DESKPAD_LIBDIR "/usr/lib/deskpad"
#endif
#define HIDE_HELPER DESKPAD_LIBDIR "/deskpad-controller-hide"
#define MAX_FF 16
#define MAX_FDS 64

static int debug;
#define LOG(...) do { if (debug) { fprintf(stderr, "deskpad-pads: " __VA_ARGS__); fputc('\n', stderr); } } while (0)

static sigset_t signals_as_usual;   /* (ours are let in only while the loop waits: none goes by between a look and the wait) */

/* ---------- finding them ---------- */

typedef struct {
	char key[64], name[64];
	int bt, dualsense, edge;
	char gamepad[64], joystick[64], sensors[64], touchpad[64], hidraw[64];
} SPad;

static void first_match(const char *pattern, const char *prefix, char *out, size_t n)
{
	glob_t g;
	out[0] = 0;
	if (glob(pattern, 0, NULL, &g) == 0) {
		const char *b = strrchr(g.gl_pathv[0], '/');
		snprintf(out, n, "%s%s", prefix, b ? b + 1 : g.gl_pathv[0]);
		globfree(&g);
	}
}

/* every DualShock 4 and DualSense the kernel's driver (hid-playstation, or hid-sony) has */
static int discover(SPad *out, int max)
{
	glob_t g;
	int n = 0;
	if (glob("/sys/bus/hid/devices/*", 0, NULL, &g) != 0)
		return 0;
	for (size_t i = 0; i < g.gl_pathc && n < max; i++) {
		const char *hid = g.gl_pathv[i], *base = strrchr(hid, '/') + 1;
		unsigned bus, vendor, product;
		if (sscanf(base, "%4x:%4x:%4x.", &bus, &vendor, &product) != 3 || vendor != 0x054c)
			continue;
		int ds = product == 0x0ce6 || product == 0x0df2;
		if (!ds && product != 0x05c4 && product != 0x09cc && product != 0x0ba0)
			continue;
		char p[PATH_MAX], drv[PATH_MAX];
		snprintf(p, sizeof p, "%s/driver", hid);
		if (!realpath(p, drv) || (!strstr(drv, "/playstation") && !strstr(drv, "/sony")))
			continue;
		SPad *pad = &out[n];
		memset(pad, 0, sizeof *pad);
		pad->bt = bus == 5, pad->dualsense = ds, pad->edge = product == 0x0df2;
		snprintf(pad->name, sizeof pad->name, "%s",
		         product == 0x0df2 ? "DualSense Edge" : ds ? "DualSense" : "DualShock 4");
		glob_t in;
		snprintf(p, sizeof p, "%s/input/input*", hid);
		if (glob(p, 0, NULL, &in) == 0) {
			for (size_t k = 0; k < in.gl_pathc; k++) {
				char name[128], uniq[64], node[64], pat[PATH_MAX + 16];
				snprintf(pat, sizeof pat, "%s/name", in.gl_pathv[k]);
				first_line(pat, name, sizeof name);
				snprintf(pat, sizeof pat, "%s/uniq", in.gl_pathv[k]);
				first_line(pat, uniq, sizeof uniq);
				if (!*pad->key && *uniq)
					for (int c = 0; uniq[c] && c < (int)sizeof pad->key - 1; c++)
						pad->key[c] = (char)(uniq[c] >= 'A' && uniq[c] <= 'Z' ? uniq[c] + 32 : uniq[c]);
				snprintf(pat, sizeof pat, "%s/event*", in.gl_pathv[k]);
				first_match(pat, "/dev/input/", node, sizeof node);
				if (!*node)
					continue;
				size_t ln = strlen(name);
				if (ln >= 14 && !strcmp(name + ln - 14, "Motion Sensors"))
					snprintf(pad->sensors, sizeof pad->sensors, "%s", node);
				else if (ln >= 8 && !strcmp(name + ln - 8, "Touchpad"))
					snprintf(pad->touchpad, sizeof pad->touchpad, "%s", node);
				else {
					snprintf(pad->gamepad, sizeof pad->gamepad, "%s", node);
					snprintf(pat, sizeof pat, "%s/js*", in.gl_pathv[k]);
					first_match(pat, "/dev/input/", pad->joystick, sizeof pad->joystick);
				}
			}
			globfree(&in);
		}
		snprintf(p, sizeof p, "%s/hidraw/hidraw*", hid);
		first_match(p, "/dev/", pad->hidraw, sizeof pad->hidraw);
		if (!*pad->key)
			snprintf(pad->key, sizeof pad->key, "%.63s", base);
		if (*pad->gamepad)
			n++;
	}
	globfree(&g);
	return n;
}

/* ---------- raw reports (hidraw) ---------- */

static uint32_t crc32_bytes(uint32_t crc, const unsigned char *p, size_t n)
{
	crc = ~crc;
	while (n--) {
		crc ^= *p++;
		for (int k = 0; k < 8; k++)
			crc = crc >> 1 ^ (0xedb88320u & -(crc & 1));
	}
	return ~crc;
}

/* a Bluetooth report's CRC: seeded with 0xa2 (the HID output report header), in its last 4 bytes */
static void bt_crc(unsigned char *data, size_t n)
{
	unsigned char seed = 0xa2;
	uint32_t crc = crc32_bytes(crc32_bytes(0, &seed, 1), data, n - 4);
	for (int i = 0; i < 4; i++)
		data[n - 4 + i] = (unsigned char)(crc >> 8 * i);
}

/* one trigger's effect: 11 bytes */
static void trigger_effect(const PadTrigger *t, unsigned char *e)
{
	memset(e, 0, 11);
	int strength = t->strength - 1;
	if (strength < 0)
		strength = 0;
	else if (strength > 7)
		strength = 7;
	if (t->mode == TRIG_RESISTANCE || t->mode == TRIG_VIBRATION) {
		int start = t->start < 0 ? 0 : t->start > 9 ? 9 : t->start;
		unsigned zones = 0;
		uint32_t force = 0;
		for (int i = start; i < 10; i++) {
			zones |= 1u << i;
			force |= (uint32_t)strength << (3 * i);
		}
		e[0] = t->mode == TRIG_RESISTANCE ? 0x21 : 0x26;
		e[1] = (unsigned char)zones, e[2] = (unsigned char)(zones >> 8);
		for (int i = 0; i < 4; i++)
			e[3 + i] = (unsigned char)(force >> 8 * i);
		if (t->mode == TRIG_VIBRATION)
			e[9] = (unsigned char)t->frequency;
	} else if (t->mode == TRIG_WEAPON) {
		int start = t->start < 2 ? 2 : t->start > 7 ? 7 : t->start, end = t->end > 8 ? 8 : t->end;
		if (end < start + 1)
			end = start + 1;
		unsigned zones = 1u << start | 1u << end;
		e[0] = 0x25;
		e[1] = (unsigned char)zones, e[2] = (unsigned char)(zones >> 8);
		e[3] = (unsigned char)strength;
	} else
		e[0] = 0x05;   /* (off: no effect) */
}

/* a DualSense output report setting both triggers and nothing else (the driver's own leave them alone) */
static int set_triggers(int fd, int bt, const PadTrigger *l2, const PadTrigger *r2, int seq)
{
	unsigned char common[47] = {0}, data[78] = {0};
	common[0] = 0x04 | 0x08;   /* (the right trigger's effect, the left's) */
	trigger_effect(r2, common + 10);
	trigger_effect(l2, common + 21);
	size_t n;
	if (bt) {
		data[0] = 0x31, data[1] = (unsigned char)((seq & 0x0f) << 4), data[2] = 0x10;
		memcpy(data + 3, common, sizeof common);
		bt_crc(data, n = 78);
	} else {
		data[0] = 0x02;
		memcpy(data + 1, common, sizeof common);
		n = 63;
	}
	return fd >= 0 && write(fd, data, n) == (ssize_t)n;
}

/* a Bluetooth DualShock 4's report interval (1..62 ms; the driver asks for 4) */
static int set_bt_poll(int fd, int ms)
{
	unsigned char data[78] = {0};
	data[0] = 0x11;
	data[1] = (unsigned char)(0x80 | 0x40 | ((ms ? ms : 4) & 0x3f));
	bt_crc(data, sizeof data);
	return fd >= 0 && write(fd, data, sizeof data) == (ssize_t)sizeof data;
}

/* ---------- the virtual devices (uinput) ---------- */

static int uinput_open(void)
{
	return open("/dev/uinput", O_RDWR | O_NONBLOCK | O_CLOEXEC);
}

static int vpad_new(char *err, size_t n)
{
	int fd = uinput_open();
	if (fd < 0) {
		snprintf(err, n, "uinput: %s", strerror(errno));
		return -1;
	}
	static const int keys[] = {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR, BTN_SELECT, BTN_START,
	                           BTN_MODE, BTN_THUMBL, BTN_THUMBR};
	static const struct { int code, lo, hi, fuzz, flat; } axes[] = {
	    {ABS_X, -32768, 32767, 16, 128}, {ABS_Y, -32768, 32767, 16, 128}, {ABS_RX, -32768, 32767, 16, 128},
	    {ABS_RY, -32768, 32767, 16, 128}, {ABS_Z, 0, 255, 0, 0}, {ABS_RZ, 0, 255, 0, 0},
	    {ABS_HAT0X, -1, 1, 0, 0}, {ABS_HAT0Y, -1, 1, 0, 0}};
	int bad = ioctl(fd, UI_SET_EVBIT, EV_SYN) < 0 || ioctl(fd, UI_SET_EVBIT, EV_KEY) < 0 ||
	          ioctl(fd, UI_SET_EVBIT, EV_ABS) < 0 || ioctl(fd, UI_SET_EVBIT, EV_FF) < 0;
	for (size_t i = 0; i < sizeof keys / sizeof *keys; i++)
		bad |= ioctl(fd, UI_SET_KEYBIT, keys[i]) < 0;
	for (size_t i = 0; i < sizeof axes / sizeof *axes; i++) {
		struct uinput_abs_setup a = {.code = (__u16)axes[i].code};
		a.absinfo.minimum = axes[i].lo, a.absinfo.maximum = axes[i].hi;
		a.absinfo.fuzz = axes[i].fuzz, a.absinfo.flat = axes[i].flat;
		bad |= ioctl(fd, UI_SET_ABSBIT, axes[i].code) < 0 || ioctl(fd, UI_ABS_SETUP, &a) < 0;
	}
	bad |= ioctl(fd, UI_SET_FFBIT, FF_RUMBLE) < 0 || ioctl(fd, UI_SET_FFBIT, FF_PERIODIC) < 0 ||
	       ioctl(fd, UI_SET_FFBIT, FF_GAIN) < 0;
	struct uinput_setup s = {.id = {BUS_USB, 0x045e, 0x028e, 0x0110}, .ff_effects_max = MAX_FF};
	snprintf(s.name, sizeof s.name, "Microsoft X-Box 360 pad");
	if (bad || ioctl(fd, UI_DEV_SETUP, &s) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) {
		snprintf(err, n, "uinput: %s", strerror(errno));
		close(fd);
		return -1;
	}
	return fd;
}

static int vmouse_new(char *err, size_t n)
{
	int fd = uinput_open();
	struct uinput_setup s = {.id = {BUS_VIRTUAL, 0, 0, 1}};
	snprintf(s.name, sizeof s.name, "Deskpad gyro mouse");
	if (fd < 0 || ioctl(fd, UI_SET_EVBIT, EV_SYN) < 0 || ioctl(fd, UI_SET_EVBIT, EV_KEY) < 0 ||
	    ioctl(fd, UI_SET_EVBIT, EV_REL) < 0 || ioctl(fd, UI_SET_KEYBIT, BTN_LEFT) < 0 ||   /* (no buttons: no mouse) */
	    ioctl(fd, UI_SET_KEYBIT, BTN_RIGHT) < 0 || ioctl(fd, UI_SET_RELBIT, REL_X) < 0 ||
	    ioctl(fd, UI_SET_RELBIT, REL_Y) < 0 || ioctl(fd, UI_DEV_SETUP, &s) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) {
		snprintf(err, n, "uinput: %s", strerror(errno));
		if (fd >= 0)
			close(fd);
		return -1;
	}
	return fd;
}

static void send_events(int fd, const Ev *ev, int n)
{
	if (fd < 0 || n <= 0)
		return;
	struct input_event out[EV_MAX_OUT + 1];
	memset(out, 0, sizeof out);
	int k = 0;
	for (int i = 0; i < n && k < EV_MAX_OUT; i++, k++)
		out[k].type = (__u16)ev[i].type, out[k].code = (__u16)ev[i].code, out[k].value = ev[i].value;
	out[k].type = EV_SYN, out[k].code = SYN_REPORT, out[k++].value = 0;
	if (write(fd, out, sizeof *out * (size_t)k) < 0) {
		/* (full, or the device gone: the next report brings it up to date) */
	}
}

static void vdestroy(int fd)
{
	if (fd >= 0) {
		ioctl(fd, UI_DEV_DESTROY);
		close(fd);
	}
}

/* ---------- hiding the real one ---------- */

/* whether this session is the one in front (0: another user's, or the login screen, is): logind's own file, as
   sd-login reads it; 1 when that can't be told */
static int session_active(void)
{
	char id[64] = "", path[128], line[128];
	const char *env = getenv("XDG_SESSION_ID");
	FILE *f;
	if (env && *env)
		snprintf(id, sizeof id, "%s", env);
	else
		first_line("/proc/self/sessionid", id, sizeof id);
	if (!*id || strchr(id, '/'))
		return 1;
	snprintf(path, sizeof path, "/run/systemd/sessions/%s", id);
	int on = 1;
	if ((f = fopen(path, "r"))) {
		while (fgets(line, sizeof line, f))
			if (!strncmp(line, "ACTIVE=", 7))
				on = line[7] == '1';
		fclose(f);
	}
	return on;
}

/* the user's access to these device files taken away (or given back), through the root helper (no password
   for the active session); what's open already keeps working. 0 when it worked, 1 when it wasn't tried (the
   session isn't in front: logind took them from it already, and gives them back when it is again) */
static int set_hidden(char nodes[][64], int n, int hide, char *err, size_t errn)
{
	if (!session_active())   /* (polkit would ask for a password where nobody sees it, and this would wait) */
		return 1;
	char *argv[16];
	int k = 0;
	const char *helper = getenv("DESKPAD_HIDE_HELPER");
	argv[k++] = "pkexec";
	argv[k++] = (char *)(helper && *helper ? helper : HIDE_HELPER);
	argv[k++] = hide ? "hide" : "show";
	for (int i = 0; i < n && k < 15; i++)
		if (access(nodes[i], F_OK) == 0)
			argv[k++] = nodes[i];
	argv[k] = NULL;
	if (k == 3)
		return 0;
	int pipefd[2];
	if (pipe2(pipefd, O_CLOEXEC) < 0) {
		snprintf(err, errn, "%s", strerror(errno));
		return -1;
	}
	pid_t pid = fork();
	if (pid == 0) {
		sigprocmask(SIG_SETMASK, &signals_as_usual, NULL);
		int null = open("/dev/null", O_RDONLY);
		if (null >= 0) {
			dup2(null, 0);
			if (null > 2)
				close(null);
		}
		dup2(pipefd[1], 1);
		dup2(pipefd[1], 2);
		execvp(argv[0], argv);
		fprintf(stderr, "pkexec: %s", strerror(errno));
		_exit(127);
	}
	close(pipefd[1]);
	char out[512];
	size_t got = 0;
	double until = now_s() + 10;   /* (the session gone to the back meanwhile: no waiting for a password) */
	int late = 0;
	while (pid > 0 && got < sizeof out - 1) {
		struct pollfd pfd = {pipefd[0], POLLIN, 0};
		double left = until - now_s();
		int ready = left > 0 ? poll(&pfd, 1, (int)(left * 1000) + 1) : 0;
		if (ready < 0 && errno == EINTR)
			continue;
		if (ready == 0) {
			late = 1;
			kill(pid, SIGTERM);
			snprintf(out, sizeof out, "pkexec: no answer");
			got = strlen(out);
			break;
		}
		ssize_t r = read(pipefd[0], out + got, sizeof out - 1 - got);
		if (r < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (r == 0)
			break;
		got += (size_t)r;
	}
	out[got] = 0;
	close(pipefd[0]);
	int status = 0;
	pid_t wp = -1;
	if (pid > 0)
		while ((wp = waitpid(pid, &status, 0)) < 0 && errno == EINTR)
			;
	if (late)
		status = 1 << 8;
	if (pid < 0 || wp < 0 || !WIFEXITED(status) || WEXITSTATUS(status)) {
		out[strcspn(out, "\n")] = 0;
		snprintf(err, errn, "%s", *out ? out : "pkexec failed");
		return -1;
	}
	return 0;
}

/* what's hidden now, told to a process of our own that has nothing else to do: should this one be killed, or crash, that one
   gives them back (the controller would be dead to everything until it was plugged in again). It's this program again,
   started with the first one hidden, reading a pipe that ends when we do */
#define MAX_HIDDEN 40

static char hidden_now[MAX_HIDDEN][64];
static int nhidden_now, keeper = -1;

static void keeper_start(void)
{
	int p[2];
	if (pipe2(p, O_CLOEXEC) < 0)
		return;
	pid_t pid = fork();
	if (pid == 0) {
		sigprocmask(SIG_SETMASK, &signals_as_usual, NULL);
		dup2(p[0], 0);
		execl("/proc/self/exe", "deskpad-pads", "--give-back", (char *)NULL);
		_exit(127);
	}
	close(p[0]);
	if (pid < 0)
		close(p[1]);
	else
		keeper = p[1];
}

static void hidden_note(char nodes[][64], int n, int hide)
{
	for (int i = 0; i < n; i++) {
		int at = 0;
		while (at < nhidden_now && strcmp(hidden_now[at], nodes[i]))
			at++;
		if (hide && at == nhidden_now && nhidden_now < MAX_HIDDEN)
			snprintf(hidden_now[nhidden_now++], sizeof hidden_now[0], "%s", nodes[i]);
		else if (!hide && at < nhidden_now)
			memcpy(hidden_now[at], hidden_now[nhidden_now - 1], sizeof hidden_now[0]), nhidden_now--;
	}
	if (hide && keeper < 0)
		keeper_start();
	char line[MAX_HIDDEN * 64 + 2] = "";   /* (all of it at once: less than a pipe takes whole) */
	size_t k = 0;
	for (int i = 0; i < nhidden_now; i++)
		k += (size_t)snprintf(line + k, sizeof line - k, "%s ", hidden_now[i]);
	line[k++] = '\n';
	if (keeper >= 0 && write(keeper, line, k) < 0) {   /* (gone: another, with the next one hidden) */
		close(keeper);
		keeper = -1;
	}
}

/* that process: the last line's the ones that are hidden */
static int give_back(void)
{
	signal(SIGINT, SIG_IGN), signal(SIGTERM, SIG_IGN), signal(SIGHUP, SIG_IGN), signal(SIGUSR1, SIG_IGN);
	char line[MAX_HIDDEN * 64 + 2], last[sizeof line] = "", err[200];
	while (fgets(line, sizeof line, stdin))
		snprintf(last, sizeof last, "%s", line);
	char nodes[8][64];   /* (the helper takes so many at a time) */
	int n = 0;
	for (char *save = NULL, *t = strtok_r(last, " \n", &save); t || n; t = strtok_r(NULL, " \n", &save)) {
		if (t && access(t, F_OK) == 0 && access(t, R_OK) != 0)
			snprintf(nodes[n++], sizeof nodes[0], "%s", t);
		if (n && (n == 8 || !t)) {
			set_hidden(nodes, n, 0, err, sizeof err);
			n = 0;
		}
		if (!t)
			break;
	}
	return 0;
}

/* ---------- one controller ---------- */

enum { R_GAMEPAD, R_SENSORS, R_TOUCHPAD, R_VIRTUAL };

typedef struct Ctl {
	SPad pad;
	int player;
	int fd[4];             /* gamepad, sensors, touchpad, the virtual pad */
	int raw, mouse, real;  /* hidraw (writing), the gyro mouse, the gamepad as written to (rumble) */
	int mapping;
	Mapper map;
	Gyro gyro;
	Gestures gest;
	int phys[4];           /* the real sticks: X Y RX RY */
	int ff[MAX_FF];        /* the virtual pad's effects: the real one's ids */
	int refused;           /* (which of them couldn't be opened for want of permission: a bit each) */
	int dropped[3];        /* (events of the gamepad, sensors or touchpad lost: nothing's right till the next report) */
	int seq, rate_n, rate, triggers_ok, poll_ok;
	double rate_since;
	int deaf;              /* (the motion sensors not listened to: see sensors_tick) */
	double count_at;       /* (when their reports are counted next) */
	char error[128], hide_error[200], mouse_error[128];
	char hidden[5][64];
	int nhidden, hiding, rehide;   /* (hiding: hidden, or to be when the session's in front again) */
	struct Ctl *next;
} Ctl;

static Ctl *ctls;
static PadConfig cfg;
static int active = -1;   /* the layout in use: an index, or -1 for every game's */

static int hide_nodes(const SPad *p, char out[][64])
{
	const char *n[5] = {p->gamepad, p->joystick, p->sensors, p->touchpad, p->hidraw};
	int k = 0;
	for (int i = 0; i < 5; i++)
		if (*n[i])
			snprintf(out[k++], 64, "%s", n[i]);
	return k;
}

static int open_node(Ctl *c, const char *path, int role, int grab, int write_too)
{
	if (!*path || c->fd[role] >= 0)
		return c->fd[role];
	int fd = open(path, (write_too ? O_RDWR : O_RDONLY) | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0 && write_too)   /* (rumble needs writing; the rest only reading) */
		fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		c->refused |= (errno == EACCES) << role;
		if (!*c->error)
			snprintf(c->error, sizeof c->error, "%s: %s", strrchr(path, '/') + 1, strerror(errno));
		return -1;
	}
	if (grab)
		ioctl(fd, EVIOCGRAB, 1);
	c->fd[role] = fd;
	return fd;
}

static void touch_size(const SPad *p, int *w, int *h)
{
	*w = 1920, *h = p->dualsense ? 1080 : 942;
	int fd = *p->touchpad ? open(p->touchpad, O_RDONLY | O_NONBLOCK | O_CLOEXEC) : -1;
	struct input_absinfo ax, ay;
	if (fd >= 0 && ioctl(fd, EVIOCGABS(ABS_X), &ax) == 0 && ioctl(fd, EVIOCGABS(ABS_Y), &ay) == 0 &&
	    ax.maximum > 0 && ay.maximum > 0)
		*w = ax.maximum + 1, *h = ay.maximum + 1;
	if (fd >= 0)
		close(fd);
}

/* a stick axis as games get it: the real stick, the gyro, the touchpad */
static int axis_value(Ctl *c, int code)
{
	int i = code == ABS_X ? 0 : code == ABS_Y ? 1 : code == ABS_RX ? 2 : 3;
	double v = c->phys[i];
	if (code == ABS_RX || code == ABS_RY)
		v = gyro_stick_value(&c->gyro, code, (int)v);
	int side = c->gest.s.stick;
	if ((side == TSTICK_RIGHT && (code == ABS_RX || code == ABS_RY)) || (side == TSTICK_LEFT && (code == ABS_X || code == ABS_Y)))
		v += c->gest.stick[code == ABS_X || code == ABS_RX ? 0 : 1] * 32767;
	return v < -32768 ? -32768 : v > 32767 ? 32767 : (int)lround(v);
}

static void sticks(Ctl *c, int right, int left, Ev *out, int *n)
{
	static const int codes[4] = {ABS_X, ABS_Y, ABS_RX, ABS_RY};
	for (int i = 0; i < 4 && *n < EV_MAX_OUT; i++)
		if ((i >= 2 && right) || (i < 2 && left))
			out[(*n)++] = (Ev){EV_ABS, codes[i], axis_value(c, codes[i])};
}

static void catch_up(Ctl *c, int role);

static void ctl_apply(Ctl *c, const PadLayout *l)
{
	if (c->pad.bt && !c->pad.dualsense)
		c->poll_ok = set_bt_poll(c->raw, cfg.bt_poll_ms), c->count_at = now_s();   /* (another rate: counted anew) */
	if (c->pad.dualsense) {
		c->triggers_ok = set_triggers(c->raw, c->pad.bt, &l->trig[0], &l->trig[1], c->seq);
		c->seq = (c->seq + 1) & 0x0f;
	}
	if (c->mapping && memcmp(c->map.map, l->map, sizeof l->map)) {   /* (another game's layout, or edited) */
		mapper_init(&c->map, l->map);
		catch_up(c, R_GAMEPAD);   /* (what's held now, where this one has it, and let go where the other had it) */
		Ev click[EV_MAX_OUT];
		int k = 0;
		if (c->gest.clicked >= 0)
			mapper_press(&c->map, c->gest.clicked, 1, click, &k);
		send_events(c->fd[R_VIRTUAL], click, k);
	}
	Ev out[EV_MAX_OUT];
	int n = 0;
	int old_side = c->gest.s.stick;
	gestures_set(&c->gest, &l->touch);
	if (old_side != c->gest.s.stick) {
		c->gest.stick[0] = c->gest.stick[1] = 0;
		sticks(c, 1, 1, out, &n);
	}
	gyro_set(&c->gyro, &l->gyro);
	if (l->gyro.output == GYRO_MOUSE && c->mouse < 0) {
		*c->mouse_error = 0;
		c->mouse = vmouse_new(c->mouse_error, sizeof c->mouse_error);
	} else if (l->gyro.output != GYRO_MOUSE && c->mouse >= 0) {
		vdestroy(c->mouse);
		c->mouse = -1;
	}
	if (l->gyro.output != GYRO_OFF) {   /* (its switch is read from the controller, Xbox pad or not) */
		open_node(c, c->pad.gamepad, R_GAMEPAD, 0, 0);
		if (l->gyro.button == PS_TOUCH || l->gyro.button == PS_TOUCHPAD)
			open_node(c, c->pad.touchpad, R_TOUCHPAD, 0, 0);
	}
	if (l->gyro.output != GYRO_STICK && (c->gyro.stick[0] || c->gyro.stick[1])) {
		c->gyro.stick[0] = c->gyro.stick[1] = 0;
		sticks(c, 1, 0, out, &n);
	}
	send_events(c->fd[R_VIRTUAL], out, n);
}

/* the real one given back: whatever of it isn't there to be read */
static void show(Ctl *c)
{
	char err[200];
	for (int i = 0; i < c->nhidden; i++)
		if (access(c->hidden[i], F_OK) == 0 && access(c->hidden[i], R_OK) != 0) {
			set_hidden(c->hidden, c->nhidden, 0, err, sizeof err);
			break;
		}
	hidden_note(c->hidden, c->nhidden, 0);
}

/* the real one hidden from games */
static void hide(Ctl *c)
{
	hidden_note(c->hidden, c->nhidden, 1);
	int r = set_hidden(c->hidden, c->nhidden, 1, c->hide_error, sizeof c->hide_error);
	c->hiding = r >= 0;
	if (r < 0) {
		LOG("couldn't hide %s: %s", c->pad.key, c->hide_error);
		show(c);   /* (some of it may have been, or be yet: it gave no answer in time) */
		return;
	}
	*c->hide_error = 0;
	c->rehide = 1;
	for (int i = 0; r == 0 && i < c->nhidden; i++)
		if (access(c->hidden[i], R_OK) == 0)
			c->rehide = 0;   /* (readable all the same, through a group: hiding it again would never end) */
}

/* again, when logind gave the device files back: it does when the session comes to the front again (after another
   user's, or the login screen), and games would see two controllers */
static void hide_again(Ctl *c)
{
	for (int i = 0; c->hiding && c->rehide && i < c->nhidden; i++)
		if (access(c->hidden[i], R_OK) == 0) {
			LOG("hiding %s again", c->pad.key);
			hide(c);
			return;
		}
}

static Ctl *ctl_new(const SPad *pad, int player)
{
	Ctl *c = calloc(1, sizeof *c);
	if (!c)
		return NULL;
	c->pad = *pad;
	c->player = player;
	c->raw = c->mouse = c->real = -1;
	for (int i = 0; i < 4; i++)
		c->fd[i] = -1;
	for (int i = 0; i < MAX_FF; i++)
		c->ff[i] = -1;
	c->rate_since = now_s();
	char nodes[5][64], err[200];
	int nn = hide_nodes(pad, nodes);
	for (int i = 0; i < nn; i++)
		if (access(nodes[i], R_OK) != 0) {
			/* (left hidden by a service that couldn't give them back: killed, or stopped too late at logout;
			   the controller would stay dead to everything until it's reconnected) */
			if (set_hidden(nodes, nn, 0, err, sizeof err) == 0)
				LOG("gave back %s", pad->key);
			break;
		}
	if (*pad->hidraw)   /* (kept open: the triggers and the rate still work once it's hidden) */
		c->raw = open(pad->hidraw, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
	const PadLayout *l = padcfg_layout(&cfg, active);
	int w, h;
	touch_size(pad, &w, &h);
	gyro_init(&c->gyro, &l->gyro);
	gestures_init(&c->gest, &l->touch, w, h);
	open_node(c, pad->sensors, R_SENSORS, 0, 0);
	if (cfg.emulate) {
		c->fd[R_VIRTUAL] = vpad_new(c->error, sizeof c->error);
		c->refused |= (c->fd[R_VIRTUAL] < 0 && access("/dev/uinput", W_OK) != 0) << R_VIRTUAL;
		if (c->fd[R_VIRTUAL] >= 0) {
			c->real = open_node(c, pad->gamepad, R_GAMEPAD, cfg.hide_real, 1);
			open_node(c, pad->touchpad, R_TOUCHPAD, !cfg.touchpad_mouse, 0);
			mapper_init(&c->map, l->map);
			c->mapping = 1;
			catch_up(c, R_GAMEPAD);
			if (cfg.hide_real) {
				c->nhidden = hide_nodes(pad, c->hidden);
				hide(c);
			}
		}
	}
	ctl_apply(c, l);
	c->count_at = now_s();   /* (after the wait for the helper) */
	LOG("connected: %s (%s)", pad->name, pad->bt ? "Bluetooth" : "USB");
	return c;
}

static void ctl_free(Ctl *c)
{
	for (int i = 0; i < 3; i++)
		if (c->fd[i] >= 0)
			close(c->fd[i]);
	vdestroy(c->fd[R_VIRTUAL]);
	vdestroy(c->mouse);
	if (c->pad.bt && !c->pad.dualsense && cfg.bt_poll_ms)   /* (the driver's own rate) */
		set_bt_poll(c->raw, 0);
	if (c->pad.dualsense && c->raw >= 0) {   /* (the triggers back to normal) */
		PadTrigger off = {TRIG_OFF, 0, 1, 1, 1};
		set_triggers(c->raw, c->pad.bt, &off, &off, c->seq);
	}
	if (c->raw >= 0)
		close(c->raw);
	if (c->hiding)
		show(c);   /* (nothing left of it when it was unplugged) */
	free(c);
}

/* rumble: the effects a game uploads to the virtual pad, uploaded again to the real one */
static void rumble(Ctl *c, int type, int code, int value)
{
	int v = c->fd[R_VIRTUAL];
	if (type == EV_UINPUT && code == UI_FF_UPLOAD) {
		struct uinput_ff_upload up = {.request_id = (__u32)value};
		if (ioctl(v, UI_BEGIN_FF_UPLOAD, &up) < 0)
			return;
		int strong = 0, weak = 0, id = up.effect.id;
		if (up.effect.type == FF_PERIODIC) {   /* (some games shake with a periodic effect: a rumble here) */
			int mag = abs(up.effect.u.periodic.magnitude) * 2;
			strong = mag > 65535 ? 65535 : mag;
		} else if (up.effect.type == FF_RUMBLE)
			strong = up.effect.u.rumble.strong_magnitude, weak = up.effect.u.rumble.weak_magnitude;
		if (c->real >= 0 && id >= 0 && id < MAX_FF) {
			struct ff_effect e = {.type = FF_RUMBLE, .id = (__s16)c->ff[id], .direction = up.effect.direction};
			e.replay = up.effect.replay;
			e.u.rumble.strong_magnitude = (__u16)strong, e.u.rumble.weak_magnitude = (__u16)weak;
			if (ioctl(c->real, EVIOCSFF, &e) == 0)
				c->ff[id] = e.id;
		}
		up.retval = 0;   /* (the real one couldn't: the game still thinks it worked) */
		ioctl(v, UI_END_FF_UPLOAD, &up);
	} else if (type == EV_UINPUT && code == UI_FF_ERASE) {
		struct uinput_ff_erase er = {.request_id = (__u32)value};
		if (ioctl(v, UI_BEGIN_FF_ERASE, &er) < 0)
			return;
		if (er.effect_id < MAX_FF && c->ff[er.effect_id] >= 0) {
			if (c->real >= 0)
				ioctl(c->real, EVIOCRMFF, c->ff[er.effect_id]);
			c->ff[er.effect_id] = -1;
		}
		er.retval = 0;
		ioctl(v, UI_END_FF_ERASE, &er);
	} else if (type == EV_FF && c->real >= 0) {
		int real = code == FF_GAIN ? FF_GAIN : code >= 0 && code < MAX_FF ? c->ff[code] : -1;
		if (real >= 0) {
			struct input_event e = {.type = EV_FF, .code = (__u16)real, .value = value};
			if (write(c->real, &e, sizeof e) < 0) {
				/* (unplugged: noticed when it's read) */
			}
		}
	}
}

/* the gyro's switch: a button, a d-pad direction, or touching the touchpad */
static void activation(Ctl *c, int role, int type, int code, int value)
{
	int b = c->gyro.s.button;
	if (b == PS_TOUCH) {
		if (role == R_TOUCHPAD && type == EV_KEY && code == BTN_TOUCH)
			gyro_press(&c->gyro, value != 0);
		return;
	}
	if (b == PS_TOUCHPAD) {
		if (role == R_TOUCHPAD && type == EV_KEY && code == BTN_LEFT)
			gyro_press(&c->gyro, value != 0);
		return;
	}
	if (role != R_GAMEPAD)
		return;
	if (b >= PS_DPAD_UP && b <= PS_DPAD_RIGHT) {
		int vertical = b == PS_DPAD_UP || b == PS_DPAD_DOWN;
		if (type == EV_ABS && code == (vertical ? ABS_HAT0Y : ABS_HAT0X))
			gyro_press(&c->gyro, b == PS_DPAD_UP || b == PS_DPAD_LEFT ? value < 0 : value > 0);
		return;
	}
	static const int codes[PS_NBUTTONS] = {BTN_SOUTH, BTN_EAST, BTN_WEST, BTN_NORTH, BTN_TL, BTN_TR, BTN_TL2,
	                                       BTN_TR2, BTN_THUMBL, BTN_THUMBR, BTN_SELECT, BTN_START, BTN_MODE, 0, 0, 0, 0, 0,
	                                       BTN_TRIGGER_HAPPY3, BTN_TRIGGER_HAPPY4, BTN_TRIGGER_HAPPY1, BTN_TRIGGER_HAPPY2};
	if (type == EV_KEY && b < PS_NBUTTONS && codes[b] == code)
		gyro_press(&c->gyro, value != 0);
}

/* one event of the gamepad's or the touchpad's, as games get it */
static void feed(Ctl *c, int role, int t, int code, int v, Ev *out, int *n)
{
	if (t != EV_SYN)
		activation(c, role, t, code, v);
	if (!c->mapping)
		return;
	if (role == R_TOUCHPAD) {
		GAction a[2];
		int k = gestures_feed(&c->gest, t, code, v, a);
		for (int j = 0; j < k; j++) {
			if (a[j].kind == G_PRESS)
				mapper_press(&c->map, a[j].source, a[j].down, out, n);
			else
				sticks(c, c->gest.s.stick == TSTICK_RIGHT, c->gest.s.stick == TSTICK_LEFT, out, n);
		}
		return;
	}
	int first = *n;
	mapper_feed(&c->map, t, code, v, out, n);
	for (int j = first; j < *n; j++) {   /* (the sticks: the real one, the gyro, the touchpad) */
		int a = out[j].code;
		if (out[j].type == EV_ABS && (a == ABS_X || a == ABS_Y || a == ABS_RX || a == ABS_RY)) {
			c->phys[a == ABS_X ? 0 : a == ABS_Y ? 1 : a == ABS_RX ? 2 : 3] = out[j].value;
			out[j].value = axis_value(c, a);
		}
	}
}

/* how one of its devices is now, asked of the kernel: after events were lost (it wasn't read for a while: a password was
   being asked for, say), when it's just been opened, and when what's held has to be told again */
static void catch_up(Ctl *c, int role)
{
	int fd = c->fd[role], dx, dy;
	if (fd < 0)
		return;
	static const int gamepad[] = {ABS_X, ABS_Y, ABS_RX, ABS_RY, ABS_Z, ABS_RZ, ABS_HAT0X, ABS_HAT0Y};
	static const int sensors[] = {ABS_X, ABS_Y, ABS_Z, ABS_RX, ABS_RY, ABS_RZ};
	const int *axes = role == R_SENSORS ? sensors : gamepad, naxes = role == R_SENSORS ? 6 : role == R_TOUCHPAD ? 2 : 8;
	Ev out[EV_MAX_OUT];
	int n = 0;
	for (int i = 0; i < naxes; i++) {
		struct input_absinfo a;
		if (ioctl(fd, EVIOCGABS(axes[i]), &a) < 0)
			continue;
		if (role == R_SENSORS)
			gyro_feed(&c->gyro, EV_ABS, axes[i], a.value, &dx, &dy);
		else
			feed(c, role, EV_ABS, axes[i], a.value, out, &n);
	}
	unsigned char keys[KEY_MAX / 8 + 1] = {0};
	if (role != R_SENSORS && ioctl(fd, EVIOCGKEY(sizeof keys), keys) >= 0)
		for (int code = BTN_MISC; code <= BTN_TRIGGER_HAPPY4; code++) {
			if (role == R_GAMEPAD && code == BTN_LEFT)   /* (the touchpad's to say) */
				continue;
			feed(c, role, EV_KEY, code, keys[code / 8] >> (code % 8) & 1, out, &n);
			if (n > EV_MAX_OUT / 2)
				send_events(c->fd[R_VIRTUAL], out, n), n = 0;
		}
	if (role == R_TOUCHPAD)
		feed(c, role, EV_SYN, SYN_REPORT, 0, out, &n);
	send_events(c->fd[R_VIRTUAL], out, n);
}

/* what came from one of its devices; 0 when it's gone (unplugged) */
static int ctl_read(Ctl *c, int role)
{
	struct input_event ev[256];
	ssize_t got = read(c->fd[role], ev, sizeof ev);
	if (got < 0)
		return errno == EAGAIN || errno == EINTR;
	if (got == 0)
		return 0;
	Ev out[EV_MAX_OUT];
	int n = 0;
	for (size_t i = 0; i < (size_t)got / sizeof *ev; i++) {
		int t = ev[i].type, code = ev[i].code, v = ev[i].value;
		if (role != R_VIRTUAL && t == EV_SYN && code == SYN_DROPPED)
			c->dropped[role] = 1;
		if (role != R_VIRTUAL && c->dropped[role]) {   /* (what's left of a report that lost its start) */
			if (t == EV_SYN && code == SYN_REPORT) {
				c->dropped[role] = 0;
				send_events(c->fd[R_VIRTUAL], out, n);
				n = 0;
				catch_up(c, role);
			}
			continue;
		}
		if (role == R_SENSORS) {
			if (t == EV_SYN && code == SYN_REPORT)
				c->rate_n++;
			int dx = 0, dy = 0, moved = gyro_feed(&c->gyro, t, code, v, &dx, &dy);
			if (moved == 1 && c->mouse >= 0) {
				Ev m[2];
				int k = 0;
				if (dx)
					m[k++] = (Ev){EV_REL, REL_X, dx};
				if (dy)
					m[k++] = (Ev){EV_REL, REL_Y, dy};
				send_events(c->mouse, m, k);
			} else if (moved == 2 && c->mapping)
				sticks(c, 1, 0, out, &n);
		} else if (role == R_VIRTUAL)
			rumble(c, t, code, v);
		else
			feed(c, role, t, code, v, out, &n);
		/* (a report's end is one there too: a button pressed and let go in one read isn't both at once. A long read is sent as
		   it goes; an event adds 34 at the most) */
		if (n > EV_MAX_OUT / 2 || (role != R_SENSORS && t == EV_SYN && code == SYN_REPORT)) {
			send_events(c->fd[R_VIRTUAL], out, n);
			n = 0;
		}
	}
	send_events(c->fd[R_VIRTUAL], out, n);
	double t = now_s();
	if (!c->deaf && t - c->rate_since >= 1.0) {
		c->rate = (int)lround(c->rate_n / (t - c->rate_since));
		c->rate_n = 0;
		c->rate_since = t;
	}
	return 1;
}

/* the motion sensors say something at every report, moved or not, 250 to 1000 times a second. They're listened to while some
   layout has the gyro (its drift is learned all the time), or it's being calibrated; else only for a moment now and then,
   to count the reports (Game Controllers shows how many). Until when (0: nothing's due) */
#define COUNT_FOR 1.1
#define COUNT_EVERY 30.0

static int gyro_used(void)
{
	int used = cfg.def.gyro.output != GYRO_OFF;
	for (int i = 0; i < cfg.nlayouts; i++)
		used |= cfg.layouts[i].gyro.output != GYRO_OFF;
	return used;
}

static void sensors_deaf(Ctl *c, int deaf)
{
	if (c->fd[R_SENSORS] < 0 || c->deaf == deaf)
		return;
	unsigned char codes[8];   /* (whole longs, or it's refused; both kinds' fit) */
	memset(codes, deaf ? 0 : 0xff, sizeof codes);
	/* (a report with nothing left in it isn't one: the kernel doesn't wake us for it) */
	struct input_mask abs = {EV_ABS, sizeof codes, (__u64)(uintptr_t)codes}, msc = {EV_MSC, sizeof codes, (__u64)(uintptr_t)codes};
	if (ioctl(c->fd[R_SENSORS], EVIOCSMASK, &abs) < 0 || ioctl(c->fd[R_SENSORS], EVIOCSMASK, &msc) < 0)
		return;
	c->deaf = deaf;
	if (!deaf) {
		c->gyro.have_stamp = 0;
		c->rate_n = 0, c->rate_since = now_s();
	}
}

static double sensors_tick(Ctl *c, double t)
{
	if (c->fd[R_SENSORS] < 0)
		return 0;
	if (gyro_used() || c->gyro.manual_on) {
		sensors_deaf(c, 0);
		c->count_at = t;
		return 0;
	}
	if (t >= c->count_at + COUNT_FOR)
		c->count_at += COUNT_FOR + COUNT_EVERY;
	if (t >= c->count_at + COUNT_FOR)   /* (long past: the computer was asleep) */
		c->count_at = t;
	sensors_deaf(c, t < c->count_at);
	return t < c->count_at ? c->count_at : c->count_at + COUNT_FOR;
}

static void ctl_tick(Ctl *c)
{
	GAction a[4];
	int k = gestures_tick(&c->gest, a, 4);
	if (!k || !c->mapping)
		return;
	Ev out[EV_MAX_OUT];
	int n = 0;
	for (int i = 0; i < k; i++)
		mapper_press(&c->map, a[i].source, a[i].down, out, &n);
	send_events(c->fd[R_VIRTUAL], out, n);
}

/* ---------- the program in front ---------- */

static Display *dpy;
static Atom a_active;
static int x_lost;
static char front[16][128];
static int nfront;
static char recent[8][200];
static int nrecent;

static int xerror(Display *d, XErrorEvent *e)
{
	(void)d, (void)e;   /* (a window that closed while it was being read) */
	return 0;
}

static int xio(Display *d)
{
	(void)d;
	return 0;
}

static void xgone(Display *d, void *arg)
{
	(void)d, (void)arg;   /* (the X server went, and the session with it: the controllers given back first) */
	x_lost = 1;
}

/* Deskpad's Control Panel: a game's layout being edited there shouldn't switch back to every game's */
static int ours(char names[][128], int n)
{
	for (int i = 0; i < n && i < 2; i++)
		if (strcasestr(names[i], "deskpad-control"))
			return 1;
	return 0;
}

static void apply_all(void)
{
	for (Ctl *c = ctls; c; c = c->next)
		ctl_apply(c, padcfg_layout(&cfg, active));
}

static void front_changed(void)
{
	Atom type;
	int fmt;
	unsigned long items, after;
	unsigned char *data = NULL;
	Window w = None;
	if (XGetWindowProperty(dpy, DefaultRootWindow(dpy), a_active, 0, 1, False, AnyPropertyType, &type, &fmt, &items,
	                       &after, &data) == Success && data && fmt == 32 && items)
		w = (Window)((unsigned long *)data)[0];
	if (data)
		XFree(data);
	char names[16][128];
	memset(names, 0, sizeof names);
	int n = w ? padcfg_window_names(dpy, w, names, 16) : 0;
	if (n == nfront && !memcmp(names, front, sizeof names[0] * (size_t)n))
		return;
	memcpy(front, names, sizeof names[0] * (size_t)n);
	nfront = n;
	if (n && !ours(names, n)) {   /* (the last few in front, for the Control Panel's "Recently in front") */
		char line[200];
		padcfg_names_text(names, n, line, sizeof line);
		int at = nrecent;
		for (int i = 0; i < nrecent; i++)
			if (!strcmp(recent[i], line))
				at = i;
		if (at == nrecent && nrecent < 8)
			nrecent++;
		if (at == nrecent)
			at = nrecent - 1;
		memmove(recent[1], recent[0], sizeof recent[0] * (size_t)at);
		snprintf(recent[0], sizeof recent[0], "%s", line);
	}
	int pick = padcfg_choose(&cfg, names, n);
	if (pick != active && !(pick < 0 && ours(names, n))) {
		active = pick;
		LOG("layout: %s", active >= 0 ? cfg.layouts[active].name : "every game");
		apply_all();
	}
}

/* ---------- XControl ---------- */

/* XControl's controller service does what this does, and only one of them can have the controllers: while it
   runs (or, at login, while it may be about to: it's set to, and starts a moment later), this lets go of them */
#define XCONTROL_GRACE 20.0

static int xcontrol;   /* 1: XControl's service has the controllers; -1: waiting for it to start; 0: ours */
static double xcontrol_until;   /* (the wait's end) */

static void close_all(void);

static void xcontrol_check(void)
{
	int was = xcontrol;
	xcontrol = padcfg_xcontrol_pid() ? 1 : now_s() < xcontrol_until ? -1 : 0;
	if (xcontrol && !was) {
		LOG("XControl's controller service %s: letting go of the controllers", xcontrol > 0 ? "runs" : "is starting");
		close_all();
	} else if (!xcontrol && was)
		LOG("XControl's controller service is gone: taking the controllers");
}

/* ---------- what it says it's doing ---------- */

static void write_state(int final)
{
	char path[1024];
	padcfg_state_path(path, sizeof path);
	if (final) {
		unlink(path);
		return;
	}
	static char last[8192];
	char buf[8192];
	size_t k = 0;
#define PUT(...) (k < sizeof buf ? (void)(k += (size_t)snprintf(buf + k, sizeof buf - k, __VA_ARGS__)) : (void)0)
	PUT("[service]\npid = %d\nlayout = %s\n", (int)getpid(), active >= 0 ? cfg.layouts[active].name : "");
	if (xcontrol)
		PUT("xcontrol = %s\n", xcontrol > 0 ? "running" : "starting");
	for (int i = 0; i < nrecent; i++)
		PUT("recent%d = %s\n", i + 1, recent[i]);
	int i = 0;
	for (Ctl *c = ctls; c; c = c->next, i++)
		PUT("\n[pad %d]\nkey = %s\nname = %s\nbus = %s\nrate = %d\nvirtual = %s\nhidden = %s\nerror = %s\n"
		    "hide_error = %s\ngyro = %s\ngyro_error = %s\ntriggers = %s\n",
		    i + 1, c->pad.key, c->pad.name, c->pad.bt ? "bluetooth" : "usb", c->rate,
		    c->fd[R_VIRTUAL] >= 0 ? "true" : "false", c->hiding && c->rehide ? "true" : "false", c->error, c->hide_error,
		    c->gyro.s.output != GYRO_OFF ? gyro_status(&c->gyro) : "", c->mouse_error,
		    c->pad.dualsense ? (c->triggers_ok ? "true" : "false") : "");
#undef PUT
	if (k >= sizeof buf || !strcmp(buf, last))
		return;
	if (save_text(path, buf, strlen(buf)) == 0)
		snprintf(last, sizeof last, "%s", buf);
}

/* ---------- the service ---------- */

static volatile sig_atomic_t quit, reload = 1, calibrate;

static void on_signal(int sig)
{
	if (sig == SIGHUP)
		reload = 1;
	else if (sig == SIGUSR1)
		calibrate = 1;
	else
		quit = 1;
}

static void close_all(void)
{
	while (ctls) {
		Ctl *c = ctls;
		ctls = c->next;
		ctl_free(c);
	}
}

/* one that couldn't be opened can be now: logind and udev give them to the user a moment after they're there, or when the
   session comes to the front (this started, or the controller was plugged in, while another was) */
static int allowed_now(const Ctl *c)
{
	const char *const paths[4] = {c->pad.gamepad, c->pad.sensors, c->pad.touchpad, "/dev/uinput"};
	for (int r = 0; r < 4; r++)
		if (c->refused >> r & 1 && access(paths[r], r == R_VIRTUAL ? W_OK : R_OK) == 0)
			return 1;
	return 0;
}

static void scan(void)
{
	SPad found[8];
	int n = discover(found, 8);
	for (Ctl **p = &ctls; *p;) {   /* (gone, or its files aren't the same: plugged in again meanwhile) */
		int still = 0;
		for (int i = 0; i < n && !still; i++)
			still = !memcmp(&found[i], &(*p)->pad, sizeof found[i]);
		if (still && allowed_now(*p))
			still = 0;
		if (!still) {
			Ctl *c = *p;
			*p = c->next;
			LOG("gone: %s", c->pad.key);
			ctl_free(c);
		} else
			p = &(*p)->next;
	}
	for (int i = 0; i < n; i++) {   /* (new: the first player number free) */
		Ctl *known = NULL;
		for (Ctl *c = ctls; c && !known; c = c->next)
			if (!strcmp(c->pad.key, found[i].key))
				known = c;
		if (known) {
			hide_again(known);
			continue;
		}
		int player = 1;
		for (int taken = 1; taken;) {
			taken = 0;
			for (Ctl *c = ctls; c; c = c->next)
				if (c->player == player)
					taken = 1;
			player += taken;
		}
		Ctl *c = ctl_new(&found[i], player), **p = &ctls;
		while (c && *p)
			p = &(*p)->next;
		if (c)
			*p = c;
	}
}

/* when each is due (as now_s has it) */
static double scan_at, state_at, xcontrol_at;
/* what tells of devices, and of XControl's state file, coming and going */
static int ino = -1, run_wd = -1, dev_wd = -1;
static char xc_path[1100];

static int only_one(void)   /* (one a user) */
{
	char lock[1100];
	padcfg_state_path(lock, sizeof lock - 8);
	strcat(lock, ".lock");
	int fd = open(lock, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	return fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) == 0;
}

static void signals_set(void)
{
	struct sigaction sa = {.sa_handler = on_signal};
	sigset_t ours;
	sigemptyset(&ours);
	sigaddset(&ours, SIGHUP), sigaddset(&ours, SIGUSR1), sigaddset(&ours, SIGTERM), sigaddset(&ours, SIGINT);
	sigprocmask(SIG_BLOCK, &ours, &signals_as_usual);
	sigaction(SIGHUP, &sa, NULL);
	sigaction(SIGUSR1, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
}

static void display_open(void)
{
	if (!(dpy = XOpenDisplay(NULL)))
		return;
	XSetErrorHandler(xerror);
	XSetIOErrorHandler(xio);
	XSetIOErrorExitHandler(dpy, xgone, NULL);
	a_active = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
	XSelectInput(dpy, DefaultRootWindow(dpy), PropertyChangeMask);
}

static void files_watch(void)
{
	ino = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	padcfg_xcontrol_path(xc_path, sizeof xc_path);
	if (ino < 0)
		return;
	dev_wd = inotify_add_watch(ino, "/dev/input", IN_CREATE | IN_DELETE | IN_ATTRIB);
	char dir[1100];   /* (XControl's state file coming or going: written anew, so moved in, each time) */
	snprintf(dir, sizeof dir, "%.*s", (int)(strrchr(xc_path, '/') - xc_path), xc_path);
	run_wd = inotify_add_watch(ino, dir, IN_CREATE | IN_MOVED_TO | IN_DELETE | IN_MOVED_FROM);
}

static int settings_read(void)   /* (0: it's been turned off) */
{
	static int emulate = -1, hide = -1, tmouse = -1;
	reload = 0;
	char was[sizeof cfg.def.name] = "";   /* (the layout in use, to go on with it: its place may have changed) */
	if (active >= 0)
		snprintf(was, sizeof was, "%s", cfg.layouts[active].name);
	padcfg_load(&cfg);
	if (!cfg.enabled)
		return 0;
	if (emulate != cfg.emulate || hide != cfg.hide_real || tmouse != cfg.touchpad_mouse) {
		close_all();   /* (what's opened, and how: everything again) */
		emulate = cfg.emulate, hide = cfg.hide_real, tmouse = cfg.touchpad_mouse;
		scan_at = 0;
	}
	nfront = -1;
	active = -1;
	for (int i = 0; *was && i < cfg.nlayouts && active < 0; i++)
		if (!strcmp(cfg.layouts[i].name, was))
			active = i;
	if (dpy)
		front_changed();
	apply_all();
	state_at = 0;
	return 1;
}

/* what's due by now. sensors_at: when their sensors have something to do next (0: nothing). Whether any of them's listened to */
static int do_due(double *sensors_at)
{
	static int was_listening;
	int listening = 0;
	double t = now_s();
	if (t >= xcontrol_at) {   /* (every few seconds while it has them: a crash leaves its file, and the wait ends) */
		int was = xcontrol;
		xcontrol_check();
		xcontrol_at = t + (xcontrol || run_wd < 0 ? 3 : 60);
		if (was != xcontrol)
			scan_at = state_at = 0;
	}
	if (t >= scan_at && !xcontrol) {
		scan();
		t = now_s();   /* (a password may have been waited for) */
		int refused = 0;
		for (Ctl *c = ctls; c; c = c->next)
			refused |= c->refused || (c->hiding && c->rehide && access(c->hidden[0], R_OK) == 0);
		scan_at = t + (refused || dev_wd < 0 ? 5 : 60);   /* (nothing to try again: /dev/input says when) */
		state_at = 0;
	}
	*sensors_at = 0;
	for (Ctl *c = ctls; c; c = c->next) {
		double due = sensors_tick(c, t);
		if (due && (!*sensors_at || due < *sensors_at))
			*sensors_at = due;
		listening |= c->fd[R_SENSORS] >= 0 && !c->deaf;
	}
	if (t >= state_at || (was_listening && !listening)) {
		write_state(0);
		state_at = t + (listening ? 1 : 60);   /* (else only what's in front changes: written then) */
	}
	return was_listening = listening;
}

typedef struct { struct pollfd fd[MAX_FDS]; Ctl *owner[MAX_FDS]; int role[MAX_FDS], n; } Waited;   /* (owner: NULL for the display's and inotify's) */

static int wait_all(Waited *q, double sensors_at)   /* (for any of their files, or till something's due. As poll says) */
{
	int n = 0;
	if (dpy)
		q->fd[n] = (struct pollfd){ConnectionNumber(dpy), POLLIN, 0}, q->owner[n] = NULL, q->role[n++] = -1;
	if (ino >= 0)
		q->fd[n] = (struct pollfd){ino, POLLIN, 0}, q->owner[n] = NULL, q->role[n++] = -1;
	double wait = fmin(state_at, xcontrol_at);
	if (!xcontrol)
		wait = fmin(wait, scan_at);
	if (sensors_at)
		wait = fmin(wait, sensors_at);
	wait = fmax(0, wait - now_s());
	for (Ctl *c = ctls; c; c = c->next) {
		for (int r = 0; r < 4 && n < MAX_FDS; r++)
			if (c->fd[r] >= 0)
				q->fd[n] = (struct pollfd){c->fd[r], POLLIN, 0}, q->owner[n] = c, q->role[n++] = r;
		double due = gestures_next_due(&c->gest);
		if (due >= 0 && due < wait)
			wait = due;
	}
	if ((dpy && XPending(dpy)) || quit || reload || calibrate)
		wait = 0;
	q->n = n;
	int ms = (int)ceil(wait * 1000);
	struct timespec ts = {ms / 1000, ms % 1000 * 1000000L};
	return ppoll(q->fd, (nfds_t)n, &ts, &signals_as_usual);
}

static void display_read(int listening)
{
	while (!x_lost && XPending(dpy)) {
		XEvent e;
		XNextEvent(dpy, &e);
		if (e.type == PropertyNotify && e.xproperty.atom == a_active) {
			front_changed();
			state_at = listening ? state_at : 0;
		}
	}
}

static void files_changed(void)   /* (a device's file came or went: looked at in a moment, once udev's done) */
{
	char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	ssize_t len;
	while ((len = read(ino, buf, sizeof buf)) > 0)
		for (char *q = buf; q < buf + len;) {
			const struct inotify_event *ev = (const struct inotify_event *)q;
			if (ev->wd != run_wd) {
				if (scan_at > now_s() + 0.4)
					scan_at = now_s() + 0.4;
			} else if (ev->len && !strcmp(ev->name, strrchr(xc_path, '/') + 1))
				xcontrol_at = 0;
			q += sizeof *ev + ev->len;
		}
}

static void unplugged(Waited *q, int i)   /* (the one whose file couldn't be read) */
{
	Ctl *c = q->owner[i];
	for (Ctl **p = &ctls; *p; p = &(*p)->next)
		if (*p == c) {
			*p = c->next;
			break;
		}
	for (int j = i + 1; j < q->n; j++)   /* (its other files: not read after it's gone) */
		if (q->owner[j] == c)
			q->fd[j].revents = 0;
	LOG("gone: %s", c->pad.key);
	ctl_free(c);
	state_at = 0;
}

int main(int argc, char **argv)
{
	if (argc > 1 && !strcmp(argv[1], "--give-back"))
		return give_back();
	debug = (argc > 1 && !strcmp(argv[1], "--debug")) || getenv("DESKPAD_DEBUG");
	if (!only_one())
		return 0;
	signals_set(), display_open(), files_watch();
	if (padcfg_xcontrol_wanted())
		xcontrol_until = now_s() + XCONTROL_GRACE;
	while (!quit && !x_lost) {
		if (reload && !settings_read())
			break;
		if (calibrate) {
			calibrate = 0;
			for (Ctl *c = ctls; c; c = c->next)
				gyro_calibrate(&c->gyro);
		}
		double sensors_at;
		int listening = do_due(&sensors_at);
		Waited q;
		int ready = wait_all(&q, sensors_at);
		if (dpy)
			display_read(listening);
		for (int i = 0; ready > 0 && i < q.n; i++) {
			if (!q.fd[i].revents || (dpy && i == 0))
				continue;
			if (!q.owner[i])
				files_changed();
			else if (!ctl_read(q.owner[i], q.role[i]))
				unplugged(&q, i);
		}
		for (Ctl *c = ctls; c; c = c->next)
			ctl_tick(c);
	}
	close_all();
	write_state(1);
	return 0;
}
