/* A machine with whatever controllers padstest.py makes up, for deskpad-pads (preloaded): what it looks for in /sys, /dev and
 * /run/systemd is in the folder $PADS_ROOT instead, and the calls that only a device answers are answered here.
 *   an input device is a pipe; what the kernel would say of its state is in FILE.state ("axis CODE VALUE", "key CODE"), and
 *   one with FILE.gone is unplugged
 *   /dev/uinput is a connection to $PADS_ROOT/uinput.sock: what's sent to the virtual device goes there, a report a message;
 *   what comes back is read as from a game
 *   the calls worth knowing of are a line each in $PADS_ROOT/log
 * A file its owner may not read is one nobody may (the tests may be run by root). */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <limits.h>
#include <linux/uinput.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define REAL(ret, name, ...) static ret (*real)(__VA_ARGS__); if (!real) real = (ret (*)(__VA_ARGS__))dlsym(RTLD_NEXT, name)

static const char *root(void) { const char *r = getenv("PADS_ROOT"); return r ? r : "/nowhere"; }

static const char *moved(const char *p, char *t)
{
	static const char *const ours[] = {"/sys/bus/hid", "/dev/input", "/dev/uinput", "/dev/hidraw", "/run/systemd"};
	for (size_t i = 0; i < sizeof ours / sizeof *ours; i++)
		if (!strncmp(p, ours[i], strlen(ours[i])))
			return snprintf(t, PATH_MAX, "%s%s", root(), p), t;
	return p;
}

static void say(const char *f, ...)
{
	char t[600];
	va_list ap;
	va_start(ap, f);
	int n = vsnprintf(t, sizeof t, f, ap);
	va_end(ap);
	snprintf(t + n, sizeof t - (size_t)n, "\n");
	char p[PATH_MAX];
	snprintf(p, sizeof p, "%s/log", root());
	REAL(int, "open", const char *, int, ...);
	int fd = real(p, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
	if (fd >= 0 && write(fd, t, strlen(t)) < 0)
		abort();
	if (fd >= 0)
		close(fd);
}

static int denied(const char *p, int write_too)
{
	struct stat st;
	return stat(p, &st) == 0 && (!(st.st_mode & S_IRUSR) || (write_too && !(st.st_mode & S_IWUSR)));
}

int access(const char *path, int mode)
{
	char t[PATH_MAX];
	REAL(int, "access", const char *, int);
	const char *p = moved(path, t);
	if (p != path && (mode & (R_OK | W_OK)) && denied(p, mode & W_OK))
		return errno = EACCES, -1;
	return real(p, mode);
}

int open(const char *path, int flags, ...)
{
	char t[PATH_MAX];
	va_list ap;
	va_start(ap, flags);
	mode_t mode = flags & O_CREAT ? va_arg(ap, mode_t) : 0;
	va_end(ap);
	REAL(int, "open", const char *, int, ...);
	const char *p = moved(path, t);
	if (p == path)
		return real(p, flags, mode);
	if (denied(p, (flags & O_ACCMODE) != O_RDONLY))
		return errno = EACCES, -1;
	if (strstr(p, "/uinput")) {
		struct sockaddr_un a = {.sun_family = AF_UNIX};
		snprintf(a.sun_path, sizeof a.sun_path, "%s/uinput.sock", root());
		int s = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
		if (connect(s, (struct sockaddr *)&a, sizeof a) < 0)
			return close(s), errno = ENODEV, -1;
		return s;
	}
	if (strstr(p, "/hidraw"))
		flags |= O_APPEND;
	return real(p, flags, mode);
}

int open64(const char *path, int flags, ...) __attribute__((alias("open")));
int __open_2(const char *path, int flags) { return open(path, flags); }     /* (what they're called when the build is fortified) */
int __open64_2(const char *path, int flags) { return open(path, flags); }

static FILE *opened(const char *path, const char *how)
{
	char t[PATH_MAX];
	REAL(FILE *, "fopen", const char *, const char *);
	return real(moved(path, t), how);
}

FILE *fopen(const char *path, const char *how) { return opened(path, how); }
FILE *fopen64(const char *path, const char *how) { return opened(path, how); }

int glob(const char *pat, int flags, int (*err)(const char *, int), glob_t *g)
{
	char t[PATH_MAX];
	REAL(int, "glob", const char *, int, int (*)(const char *, int), glob_t *);
	return real(moved(pat, t), flags, err, g);
}

int glob64(const char *pat, int flags, int (*err)(const char *, int), glob64_t *g) { return glob(pat, flags, err, (glob_t *)g); }

int inotify_add_watch(int fd, const char *path, uint32_t mask)
{
	char t[PATH_MAX];
	REAL(int, "inotify_add_watch", int, const char *, uint32_t);
	return real(fd, moved(path, t), mask);
}

/* whose it is: "event3" ("" not one of ours) */
static const char *node(int fd, char *t, char *full)
{
	char l[40];
	snprintf(l, sizeof l, "/proc/self/fd/%d", fd);
	ssize_t n = readlink(l, full, PATH_MAX - 20);
	full[n > 0 ? n : 0] = 0;
	const char *b = strstr(full, "/dev/input/");
	return b && !strncmp(full, root(), strlen(root())) ? snprintf(t, 40, "%.39s", b + 11), t : "";
}

ssize_t read(int fd, void *buf, size_t n)
{
	char t[40], full[PATH_MAX], gone[PATH_MAX + 10];
	REAL(ssize_t, "read", int, void *, size_t);
	if (*node(fd, t, full)) {
		snprintf(gone, sizeof gone, "%s.gone", strtok(full, " "));
		struct stat st;
		if (stat(gone, &st) == 0)
			return errno = ENODEV, -1;
	}
	return real(fd, buf, n);
}

ssize_t __read_chk(int fd, void *buf, size_t n, size_t most) { (void)most; return read(fd, buf, n); }

/* (what's written to an input device: an effect played) */
ssize_t write(int fd, const void *buf, size_t n)
{
	char t[40], full[PATH_MAX];
	REAL(ssize_t, "write", int, const void *, size_t);
	if (!*node(fd, t, full))
		return real(fd, buf, n);
	const struct input_event *e = buf;
	say("%s write %d %d %d", t, e->type, e->code, e->value);
	return (ssize_t)n;
}

static int state(const char *full, const char *kind, int code, int *value)
{
	char p[PATH_MAX + 10], line[100], k[20];
	int c, v = 0, found = 0;
	snprintf(p, sizeof p, "%s.state", full);
	FILE *f = opened(p, "r");
	while (f && fgets(line, sizeof line, f))
		if (sscanf(line, "%19s %d %d", k, &c, &v) >= 2 && !strcmp(k, kind) && c == code)
			*value = v, found = 1;
	if (f)
		fclose(f);
	return found;
}

int ioctl(int fd, unsigned long req, ...)
{
	va_list ap;
	va_start(ap, req);
	void *arg = va_arg(ap, void *);
	va_end(ap);
	REAL(int, "ioctl", int, unsigned long, ...);
	char t[40], full[PATH_MAX];
	const char *who = node(fd, t, full);
	unsigned nr = _IOC_NR(req);
	if (_IOC_TYPE(req) == UINPUT_IOCTL_BASE) {
		if (req == UI_DEV_SETUP)
			say("made %s", ((struct uinput_setup *)arg)->name);
		else if (req == UI_BEGIN_FF_UPLOAD) {   /* (the game's: request_id is what the test sent: strong magnitude * 16 + its id) */
			struct uinput_ff_upload *u = arg;
			u->effect = (struct ff_effect){.type = FF_RUMBLE, .id = (__s16)(u->request_id % 16)};
			u->effect.u.rumble.strong_magnitude = (__u16)(u->request_id / 16);
		} else if (req == UI_BEGIN_FF_ERASE)
			((struct uinput_ff_erase *)arg)->effect_id = ((struct uinput_ff_erase *)arg)->request_id;
		else if (req == UI_END_FF_UPLOAD || req == UI_END_FF_ERASE)
			say("answered");
		return 0;
	}
	if (_IOC_TYPE(req) != 'E' || !*who)
		return real(fd, req, arg);
	if (req == EVIOCGRAB)
		say("%s grab", who);
	else if (req == EVIOCSFF) {
		static int next = 40;   /* (the real one's ids: not the game's) */
		struct ff_effect *e = arg;
		if (e->id == -1)
			e->id = (__s16)next++;
		say("%s effect %d strong %d", who, e->id, e->u.rumble.strong_magnitude);
	} else if (req == EVIOCRMFF)
		say("%s erase %d", who, (int)(intptr_t)arg);
	else if (req == EVIOCSMASK) {
		const struct input_mask *m = arg;
		if (m->codes_size % sizeof(long))   /* (as the kernel has it) */
			return errno = EINVAL, -1;
		say("%s %s %u", who, *(unsigned char *)(uintptr_t)m->codes_ptr ? "heard" : "deaf", m->type);
	} else if (nr >= 0x40 && nr < 0x40 + ABS_CNT) {
		struct input_absinfo *a = arg;
		int v = 0;
		if (!state(full, "axis", (int)nr - 0x40, &v))
			return errno = EINVAL, -1;
		*a = (struct input_absinfo){.value = v, .maximum = 1919};
	} else if (nr == 0x18) {
		memset(arg, 0, _IOC_SIZE(req));
		for (int c = 0; c < KEY_MAX; c++) {
			int v;
			if (c / 8 < (int)_IOC_SIZE(req) && state(full, "key", c, &v))
				((unsigned char *)arg)[c / 8] |= (unsigned char)(1 << c % 8);
		}
	} else
		return errno = EINVAL, -1;
	return 0;
}
