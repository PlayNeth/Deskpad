/* The Control Panel's dealings with the system: running a command and reading what it says, and
 * over D-Bus, logind (what the computer can do: sleep, hibernate; what the power buttons do) and the
 * power profiles service. */
#define _GNU_SOURCE
#include "cpl.h"
#include "config.h"
#include "sys.h"

#include <X11/Xatom.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define LOGIN1 "org.freedesktop.login1", "/org/freedesktop/login1", "org.freedesktop.login1.Manager"

static const char *logind_can(const char *what)   /* ("Suspend", "Hibernate"...: yes, no, challenge or na) */
{
	static char answers[8][16];
	static int next;
	char method[32];
	snprintf(method, sizeof method, "Can%s", what);
	char *out = answers[next];
	next = (next + 1) % 8;
	if (bus_call_string(LOGIN1, method, out, sizeof answers[0]) != 0)
		snprintf(out, sizeof answers[0], "na");
	return out;
}

int logind_get(const char *prop, char *out, size_t n)
{
	return bus_get_string(LOGIN1, prop, out, n);
}

/* is there a login manager (systemd-logind, elogind) on the bus? (asked once: it doesn't come and go) */
int logind_present(void)
{
	static int present = -1;
	if (present < 0) {
		sd_bus *b = bus_system();
		sd_bus_message *r = NULL;
		int has = 0;
		present = b && sd_bus_call_method(b, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
		                                  "NameHasOwner", NULL, &r, "s", "org.freedesktop.login1") >= 0 &&
		          sd_bus_message_read(r, "b", &has) > 0 && has;
		sd_bus_message_unref(r);
	}
	return present;
}

/* what the computer can do ("PowerOff", "Reboot", "Suspend", "Hibernate"): logind's answer, or without one
   (seatd's systems: deskpad-session does it as root) what the kernel offers */
int power_can(const char *what)
{
	int down = !strcmp(what, "PowerOff") || !strcmp(what, "Reboot");
	if (logind_present()) {
		const char *a = logind_can(what);
		return down ? strcmp(a, "no") != 0 : !strcmp(a, "yes") || !strcmp(a, "challenge");
	}
	if (down)
		return 1;
	char states[128] = "";
	FILE *f = fopen("/sys/power/state", "r");
	if (f) {
		if (!fgets(states, sizeof states, f))
			*states = 0;
		fclose(f);
	}
	const char *want = !strcmp(what, "Suspend") ? "mem" : "disk";
	for (char *save = NULL, *w = strtok_r(states, " \n", &save); w; w = strtok_r(NULL, " \n", &save))
		if (!strcmp(w, want))
			return 1;
	return 0;
}

/* logind reads its settings again when told to (SIGHUP), and says nothing on the bus when it does: its
 * files are watched instead, and the settings read again a moment after they change */
static int conf_fd = -1, conf_dir_wd = -1;
static void (*conf_cb)(void);

/* where logind's settings are: systemd's, or elogind's on a computer without systemd */
static const char *conf_base(void)
{
	struct stat sb;
	return stat("/run/systemd/system", &sb) != 0 && stat("/etc/elogind", &sb) == 0 ? "/etc/elogind" : "/etc/systemd";
}

static void conf_settled(void *arg)
{
	(void)arg;
	if (conf_cb)
		conf_cb();
}

static void conf_readable(void *arg)
{
	(void)arg;
	char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	ssize_t r;
	while ((r = read(conf_fd, buf, sizeof buf)) > 0)
		for (char *p = buf; p < buf + r; p += sizeof(struct inotify_event) + ((struct inotify_event *)p)->len) {
			struct inotify_event *ev = (struct inotify_event *)p;
			if (ev->wd == conf_dir_wd && ev->mask & IN_IGNORED)   /* (the folder went: watched again once it's back) */
				conf_dir_wd = -1;
			else if (ev->len && !strcmp(ev->name, "logind.conf.d") && conf_dir_wd < 0) {   /* (made just now) */
				char dir[64];
				snprintf(dir, sizeof dir, "%s/logind.conf.d", conf_base());
				conf_dir_wd = inotify_add_watch(conf_fd, dir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE);
			}
		}
	/* (twice: logind may take a moment to read them, after whoever wrote them told it to) */
	ui_timer_cancel(conf_settled, NULL);
	ui_timer_cancel(conf_settled, (void *)1);
	ui_timer(500, conf_settled, NULL);
	ui_timer(2500, conf_settled, (void *)1);
}

void logind_watch(void (*cb)(void))
{
	conf_cb = cb;
	if (!cb) {
		if (conf_fd >= 0) {
			ui_unwatch(conf_fd);
			close(conf_fd);
		}
		conf_fd = conf_dir_wd = -1;
		ui_timer_cancel(conf_settled, NULL);
		ui_timer_cancel(conf_settled, (void *)1);
		return;
	}
	if (conf_fd >= 0)
		return;
	conf_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (conf_fd < 0)
		return;
	char dir[64];
	snprintf(dir, sizeof dir, "%s", conf_base());
	inotify_add_watch(conf_fd, dir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE | IN_CREATE | IN_ONLYDIR);
	snprintf(dir, sizeof dir, "%s/logind.conf.d", conf_base());
	conf_dir_wd = inotify_add_watch(conf_fd, dir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE);
	ui_watch(conf_fd, conf_readable, NULL);
}

/* ---- power profiles: power-profiles-daemon (or tuned-ppd), under either of its names ---- */

static const char *const ppd[][3] = {
    {"org.freedesktop.UPower.PowerProfiles", "/org/freedesktop/UPower/PowerProfiles", "org.freedesktop.UPower.PowerProfiles"},
    {"net.hadess.PowerProfiles", "/net/hadess/PowerProfiles", "net.hadess.PowerProfiles"}};

static int ppd_which = -1;

/* the profiles: an array of dicts, each with "Profile" (a string) */
static int ppd_profiles(int w, char names[][32], int max)
{
	sd_bus_message *m = NULL;
	int n = 0;
	if (sd_bus_get_property(bus_system(), ppd[w][0], ppd[w][1], ppd[w][2], "Profiles", NULL, &m, "aa{sv}") < 0)
		return 0;
	if (sd_bus_message_enter_container(m, 'a', "a{sv}") > 0)
		while (n < max && sd_bus_message_enter_container(m, 'a', "{sv}") > 0) {
			int got = 0;
			while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
				const char *key = NULL, *val = NULL;
				if (sd_bus_message_read(m, "s", &key) > 0 && !strcmp(key, "Profile") && !got &&
				    sd_bus_message_enter_container(m, 'v', "s") > 0) {
					if (sd_bus_message_read(m, "s", &val) > 0) {
						snprintf(names[n], 32, "%s", val);
						got = 1;
					}
					sd_bus_message_exit_container(m);
				} else
					sd_bus_message_skip(m, "v");
				sd_bus_message_exit_container(m);
			}
			sd_bus_message_exit_container(m);
			n += got;
		}
	sd_bus_message_unref(m);
	return n;
}

int ppd_get(char *active, size_t an, char names[][32], int max)
{
	if (!bus_system())
		return -1;
	for (int w = 0; w < 2; w++) {
		if (bus_get_string(ppd[w][0], ppd[w][1], ppd[w][2], "ActiveProfile", active, an) != 0)
			continue;
		ppd_which = w;
		int n = ppd_profiles(w, names, max);
		bus_kick();
		return n;
	}
	return -1;
}

int ppd_set(const char *name)
{
	if (ppd_which < 0 || !bus_system())
		return -1;
	int r = sd_bus_set_property(bus_system(), ppd[ppd_which][0], ppd[ppd_which][1], ppd[ppd_which][2], "ActiveProfile",
	                            NULL, "s", name);
	bus_kick();
	return r < 0 ? -1 : 0;
}

sd_bus_slot *ppd_watch(void (*cb)(void *), void *arg)
{
	return ppd_which < 0 ? NULL : bus_on_changed(ppd[ppd_which][0], ppd[ppd_which][1], ppd[ppd_which][2], cb, arg);
}

/* ---- ending the session, or putting the computer to sleep ---- */

int deskpad_running(void)
{
	Display *d = ui_display();
	Atom check = XInternAtom(d, "_NET_SUPPORTING_WM_CHECK", False), name = XInternAtom(d, "_NET_WM_NAME", False);
	Atom t;
	int fmt;
	unsigned long nitems, after;
	unsigned char *data = NULL;
	int r = 0;
	if (XGetWindowProperty(d, DefaultRootWindow(d), check, 0, 1, False, XA_WINDOW, &t, &fmt, &nitems, &after, &data) ==
	        Success && data && nitems == 1 && fmt == 32) {
		Window w = *(Window *)data;
		XFree(data);
		data = NULL;
		if (XGetWindowProperty(d, w, name, 0, 32, False, AnyPropertyType, &t, &fmt, &nitems, &after, &data) == Success &&
		    data)
			r = !strncmp((char *)data, "Deskpad", 7);
	}
	if (data)
		XFree(data);
	return r;
}

/* deskpad-session: through systemd, elogind, or as root without them */
static void session_run(const char *what)
{
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	int lock = config_bool(c, "screensaver", "lock_on_sleep", 1);
	config_free(c);
	char *argv[] = {DESKPAD_LIBDIR "/deskpad-session", (char *)what, lock ? "--lock" : NULL, NULL};
	sys_spawn(argv);
}

/* what: logoff, poweroff, reboot (Deskpad closes the windows first, as Windows did), suspend, hibernate */
void session_do(const char *what)
{
	if (!strcmp(what, "suspend") || !strcmp(what, "hibernate")) {
		session_run(what);
		return;
	}
	if (deskpad_running()) {
		char cmd[64];
		snprintf(cmd, sizeof cmd, "end-session %s", what);
		ui_deskpad_command(cmd);
		return;
	}
	if (strcmp(what, "logoff"))   /* (another window manager: straight to it) */
		session_run(what);
}

/* ---------- commands and files ---------- */

void sys_shell(const char *cmd)
{
	char *argv[] = {"/bin/sh", "-c", (char *)cmd, NULL};
	sys_spawn(argv);
}

void sys_capture(const char *cmd, char *out, size_t n)
{
	char full[1024];
	snprintf(full, sizeof full, "LC_ALL=C timeout 3 %s 2>/dev/null", cmd);   /* (a command that hangs: not the window) */
	FILE *p = popen(full, "r");
	size_t got = p ? fread(out, 1, n - 1, p) : 0;
	out[got] = 0;
	if (p)
		pclose(p);
}

int sys_write_file(const char *path, const char *text)
{
	static char old[65536];
	old[0] = 0;
	FILE *f = fopen(path, "r");
	size_t got = f ? fread(old, 1, sizeof old - 1, f) : 0;
	int had = f != NULL;
	if (f)
		fclose(f);
	old[got] = 0;
	if (!text)
		return had ? (unlink(path) == 0 ? 1 : -1) : 0;
	if (had && !strcmp(old, text))
		return 0;
	config_make_dirs_for(path, 0755);
	char tmp[PATH_MAX + 16];
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	if (!(f = fopen(tmp, "w")))
		return -1;
	int ok = fputs(text, f) >= 0;
	ok = fclose(f) == 0 && ok;
	if (!ok || rename(tmp, path) != 0) {
		unlink(tmp);
		return -1;
	}
	return 1;
}

/* a command run in the background, its output gathered; done(exit code, output) when it ends (pkexec asks for
 * a password meanwhile: the windows stay alive) */
typedef struct Job {
	int fd;
	pid_t pid;
	char out[2048];
	size_t len;
	char *all;          /* (sys_run_bg_all: the whole of its output, up to max) */
	size_t alen, acap, max;
	void (*done)(int code, const char *out, void *arg);
	void *arg;
} Job;

static void job_readable(void *p)
{
	Job *j = p;
	char buf[8192];
	ssize_t r = read(j->fd, buf, j->max ? sizeof buf : 512);
	if (r > 0 && j->max) {
		if (j->alen < j->max) {
			size_t take = (size_t)r < j->max - j->alen ? (size_t)r : j->max - j->alen;
			if (j->alen + take + 1 > j->acap) {   /* (doubled: a big log isn't copied over and over) */
				size_t cap = j->acap ? j->acap : 65536;
				while (cap < j->alen + take + 1)
					cap *= 2;
				char *g = realloc(j->all, cap);
				if (!g)
					return;
				j->all = g, j->acap = cap;
			}
			memcpy(j->all + j->alen, buf, take);
			j->alen += take;
			j->all[j->alen] = 0;
		}
		return;
	}
	if (r > 0) {
		for (ssize_t i = 0; i < r; i++) {   /* (the end of it kept: that's where errors are) */
			if (j->len + 1 >= sizeof j->out) {
				memmove(j->out, j->out + 512, j->len - 512);
				j->len -= 512;
			}
			j->out[j->len++] = buf[i];
		}
		j->out[j->len] = 0;
		return;
	}
	if (r < 0 && errno == EINTR)
		return;
	ui_unwatch(j->fd);
	close(j->fd);
	int st = 0;
	while (waitpid(j->pid, &st, 0) < 0 && errno == EINTR)
		;
	int code = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
	while (j->len && (j->out[j->len - 1] == '\n' || j->out[j->len - 1] == ' '))
		j->out[--j->len] = 0;
	if (j->done)
		j->done(code, j->max ? (j->all ? j->all : "") : j->out, j->arg);
	free(j->all);
	free(j);
}

static int run_bg(char *const argv[], const char *input, size_t max, void (*done)(int code, const char *out, void *arg),
                  void *arg)
{
	Job *j = calloc(1, sizeof *j);
	int fds[2], in[2] = {-1, -1};
	if (!j || pipe(fds) != 0) {
		free(j);
		return -1;
	}
	if (input && pipe(in) != 0) {
		close(fds[0]);
		close(fds[1]);
		free(j);
		return -1;
	}
	pid_t p = fork();
	if (p == 0) {
		if (input) {
			dup2(in[0], 0);
			close(in[0]);
			close(in[1]);
		}
		dup2(fds[1], 1);
		if (!max)
			dup2(fds[1], 2);
		else {   /* (its output alone: pkexec's own words aren't part of it) */
			int nul = open("/dev/null", O_WRONLY);
			if (nul >= 0)
				dup2(nul, 2), close(nul);
		}
		close(fds[0]);
		close(fds[1]);
		execvp(argv[0], argv);
		_exit(127);
	}
	close(fds[1]);
	if (input) {   /* (small: the pipe holds it all; then closed, so the reader sees its end) */
		close(in[0]);
		if (p > 0) {
			size_t len = strlen(input), off = 0;
			while (off < len) {
				ssize_t w = write(in[1], input + off, len - off);
				if (w < 0 && errno == EINTR)
					continue;
				if (w <= 0)
					break;
				off += (size_t)w;
			}
		}
		close(in[1]);
	}
	if (p < 0) {
		close(fds[0]);
		free(j);
		return -1;
	}
	fcntl(fds[0], F_SETFD, FD_CLOEXEC);
	j->fd = fds[0];
	j->pid = p;
	j->max = max;
	j->done = done;
	j->arg = arg;
	if (ui_watch(j->fd, job_readable, j) < 0) {   /* (nothing would hear it end: not left running) */
		kill(p, SIGTERM);
		close(j->fd);
		while (waitpid(p, NULL, 0) < 0 && errno == EINTR)
			;
		free(j);
		return -1;
	}
	return 0;
}

int sys_run_bg_input(char *const argv[], const char *input, void (*done)(int code, const char *out, void *arg), void *arg)
{
	return run_bg(argv, input, 0, done, arg);
}

int sys_run_bg(char *const argv[], void (*done)(int code, const char *out, void *arg), void *arg)
{
	return run_bg(argv, NULL, 0, done, arg);
}

int sys_run_bg_all(char *const argv[], size_t max, void (*done)(int code, const char *out, void *arg), void *arg)
{
	return run_bg(argv, NULL, max ? max : 1, done, arg);
}

void sys_capture_argv(char *const argv[], char *out, size_t n)
{
	if (!out || !n)
		return;
	out[0] = 0;
	int fds[2];
	if (pipe2(fds, O_CLOEXEC) != 0)
		return;
	pid_t p = fork();
	if (p == 0) {
		dup2(fds[1], 1);
		int nul = open("/dev/null", O_WRONLY);
		if (nul >= 0) {
			dup2(nul, 2);
			if (nul > 2)
				close(nul);
		}
		close(fds[0]);
		close(fds[1]);
		setenv("LC_ALL", "C", 1);
		execvp(argv[0], argv);
		_exit(127);
	}
	close(fds[1]);
	if (p < 0) {
		close(fds[0]);
		return;
	}
	size_t got = 0;
	for (;;) {
		ssize_t r = read(fds[0], out + got, n - 1 - got);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			break;
		got += (size_t)r;
		if (got >= n - 1)
			break;
	}
	out[got] = 0;
	close(fds[0]);
	while (waitpid(p, NULL, 0) < 0 && errno == EINTR)
		;
}

/* the window a program made (WM_STATE: what Deskpad frames), at or under w */
Window cpl_client_window(Display *d, Window w, int depth)
{
	Atom ws = XInternAtom(d, "WM_STATE", False), type = None;
	int fmt;
	unsigned long n, after;
	unsigned char *v = NULL;
	if (XGetWindowProperty(d, w, ws, 0, 0, False, AnyPropertyType, &type, &fmt, &n, &after, &v) == Success && v)
		XFree(v);
	if (type != None)
		return w;
	Window r, p, *kids = NULL, found = None;
	unsigned nk = 0;
	if (depth < 4 && XQueryTree(d, w, &r, &p, &kids, &nk))
		for (unsigned i = 0; i < nk && !found; i++)
			found = cpl_client_window(d, kids[i], depth + 1);
	if (kids)
		XFree(kids);
	return found;
}

/* a status bar of one part, with its widget's text */
void cpl_draw_status(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_THIN_IN);
	BFont *f = ui_font(0);
	font_draw_fit(f, s, wd->x + 5, wd->y + (wd->h - font_height(f)) / 2 + font_ascent(f), wd->w - 10, C_TEXT, wd->text);
}
