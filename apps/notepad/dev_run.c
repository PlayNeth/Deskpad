/* Developer mode's programs: which command compiles, builds or runs the document (and whether its tool is on this
 * system), and running it: its output read as it comes, what's typed in Run's box sent to it, stopping it. */
#define _GNU_SOURCE
#include "dev_internal.h"
#include "i18n.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

/* ---------- the commands ---------- */

/* a program on PATH (or a path to one): where; 0 when there's none */
int on_path(const char *prog, char *out, size_t n)
{
	if (!prog || !*prog)
		return 0;
	if (strchr(prog, '/')) {
		snprintf(out, n, "%s", prog);
		return access(prog, X_OK) == 0;
	}
	const char *p = getenv("PATH");
	char buf[8192];
	snprintf(buf, sizeof buf, "%s", p && *p ? p : "/usr/local/bin:/usr/bin:/bin");
	for (char *save = NULL, *d = strtok_r(buf, ":", &save); d; d = strtok_r(NULL, ":", &save)) {
		snprintf(out, n, "%s/%s", d, prog);
		struct stat st;
		if (stat(out, &st) == 0 && S_ISREG(st.st_mode) && access(out, X_OK) == 0)
			return 1;
	}
	return 0;
}

/* a command's word that's no program's name: the shell's own, or one only the shell can work out */
static int shells_word(const char *w)
{
	static const char *const own[] = {"cd", ".", "source", ":", "!", "{", "export", "unset", "set", "umask", "ulimit",
	                                  "exec", "eval", "command", "trap", "if", "for", "while", "until", "case"};
	for (int i = 0; i < LEN(own); i++)
		if (!strcmp(w, own[i]))
			return 1;
	return *w == '~' || strpbrk(w, "$`(") != NULL;
}

/* a command's program: its first word but for VAR=value before it, unquoted ("" for ./%e, the program built, and for
   the shell's own: cd src && make) */
void cmd_prog(const char *cmd, char *out, size_t n)
{
	*out = 0;
	const char *p = cmd;
	for (;;) {
		while (*p == ' ' || *p == '\t')
			p++;
		const char *a = p;
		size_t k = 0;
		char q = 0;
		while (*p && (q || !strchr(" \t;&|<>", *p))) {
			if (!q && (*p == '"' || *p == '\''))
				q = *p;
			else if (q && *p == q)
				q = 0;
			else if (k + 1 < n)
				out[k++] = *p;
			p++;
		}
		out[k] = 0;
		if (!strchr(out, '=') || strchr(out, '/') || a == p)
			break;
	}
	if (!strncmp(out, "./", 2) || strstr(out, "%e") || strstr(out, "%f") || shells_word(out))
		*out = 0;
}

/* a tool's version, from its --version (kept: asked once each) */
const char *dev_tool_version(const char *prog)
{
	static struct { char prog[64], ver[48]; } seen[24];
	static int nseen;
	for (int i = 0; i < nseen; i++)
		if (!strcmp(seen[i].prog, prog))
			return seen[i].ver;
	char path[PATH_MAX], cmd[PATH_MAX + 64], line[512] = "";
	if (!on_path(prog, path, sizeof path))
		return "";
	if (strchr(path, '\''))
		return "";
	/* (one that doesn't know --version may start whatever it does: not waited for long, nor given anything to read) */
	snprintf(cmd, sizeof cmd, "timeout -k 1 2 '%s' %s 2>&1 </dev/null", path, !strcmp(prog, "go") ? "version" : "--version");
	FILE *f = popen(cmd, "r");
	if (f) {
		if (!fgets(line, sizeof line, f))
			*line = 0;
		while (fgetc(f) != EOF)
			;
		pclose(f);
	}
	char ver[48] = "";
	for (char *s = line; *s; s++)   /* (its first number with a dot in it: 16.2.1, 3.13.1) */
		if (*s >= '0' && *s <= '9' && (s == line || s[-1] == ' ' || s[-1] == 'v' || s[-1] == 'o')) {
			size_t k = 0;
			int dot = 0;
			while (k + 1 < sizeof ver && ((s[k] >= '0' && s[k] <= '9') || s[k] == '.'))
				dot |= s[k] == '.', ver[k] = s[k], k++;
			ver[k] = 0;
			if (dot)
				break;
			*ver = 0;
		}
	if (nseen < 24) {
		snprintf(seen[nseen].prog, sizeof seen[nseen].prog, "%s", prog);
		snprintf(seen[nseen].ver, sizeof seen[nseen].ver, "%s", ver);
		return seen[nseen++].ver;
	}
	return "";
}

int dev_tool_path(const char *prog, char *out, size_t n) { return on_path(prog, out, n); }

/* a command for the document: %f its name, %e that without its extension, %d its folder (each made safe inside
   double quotes, as the commands quote them) */
static void expand(const char *cmd, const char *path, char *out, size_t n)
{
	char dir[PATH_MAX], name[PATH_MAX], base[PATH_MAX];
	dir_of(path, dir, sizeof dir);
	snprintf(name, sizeof name, "%s", path_name(path));
	snprintf(base, sizeof base, "%s", name);
	char *dot = strrchr(base, '.');
	if (dot && dot != base)
		*dot = 0;
	size_t k = 0;
	for (const char *p = cmd; *p && k + 1 < n; p++) {
		const char *put = NULL;
		if (*p == '%' && (p[1] == 'f' || p[1] == 'e' || p[1] == 'd')) {
			put = p[1] == 'f' ? name : p[1] == 'e' ? base : dir;
			p++;
		} else if (*p == '%' && p[1] == '%') {
			out[k++] = '%';
			p++;
			continue;
		}
		if (!put) {
			out[k++] = *p;
			continue;
		}
		for (; *put && k + 2 < n; put++) {
			if (strchr("\"$`\\", *put))
				out[k++] = '\\';
			out[k++] = *put;
		}
	}
	out[k] = 0;
}

static int has_makefile(const char *dir)
{
	static const char *const names[] = {"Makefile", "makefile", "GNUmakefile"};
	char p[PATH_MAX + 16];
	for (int i = 0; i < 3; i++) {
		snprintf(p, sizeof p, "%s/%s", dir, names[i]);
		if (access(p, R_OK) == 0)
			return 1;
	}
	return 0;
}

/* the command a document would run for what (DEV_COMPILE, _BUILD, _RUN); "" none */
const char *doc_cmd(Doc *d, int what)
{
	static char buf[1024];
	if (!d)
		return "";
	if (what == DEV_BUILD && *d->path && d->lang != LANG_MARKDOWN && d->lang != LANG_HTML && d->lang != LANG_INI) {
		char dir[PATH_MAX];
		dir_of(d->path, dir, sizeof dir);
		if (d->lang == LANG_MAKE || (dc.use_make && (d->lang == LANG_C || d->lang == LANG_CPP) && has_makefile(dir)))
			return "make";   /* (C's and C++'s: a folder's Makefile builds them; other languages' files have their own) */
	}
	snprintf(buf, sizeof buf, "%s", dev_cmd(d->lang, what - DEV_COMPILE));
	return buf;
}

/* ---------- running ---------- */

static double since(const struct timespec *t0)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)(t.tv_sec - t0->tv_sec) + (double)(t.tv_nsec - t0->tv_nsec) / 1e9;
}

static void finished(Dev *dv, int status);

static void reap(void *arg)
{
	Dev *dv = arg;
	if (dv->pid <= 0)
		return;
	int st;
	pid_t r = waitpid(dv->pid, &st, WNOHANG);
	if (r == 0) {
		ui_timer(40, reap, dv);
		return;
	}
	finished(dv, r < 0 ? -1 : st);
}

static void readable(void *arg)
{
	Dev *dv = arg;
	char buf[65536];
	for (int k = 0; k < 16; k++) {
		ssize_t r = read(dv->fd, buf, sizeof buf);
		if (r > 0) {
			out_feed(dv, dv->pane, buf, (size_t)r);
			continue;
		}
		if (r < 0 && (errno == EINTR))
			continue;
		if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			return;
		/* (the end: nothing more will come, or the terminal it had is gone: EIO) */
		ui_unwatch(dv->fd);
		close(dv->fd);
		dv->fd = -1;
		reap(dv);
		return;
	}
}

static void hard_kill(void *arg)
{
	Dev *dv = arg;
	if (dv->pid <= 0)
		return;
	kill(-dv->pid, SIGKILL);
	ui_timer(40, reap, dv);   /* (what it started and left on its own may keep its output open: not waited for) */
}

void run_stop(Dev *dv)
{
	if (dv->pid <= 0)
		return;
	dv->killed = 1;
	kill(-dv->pid, SIGTERM);
	if (dv->what == DEV_RUN && dv->fd >= 0)
		kill(-dv->pid, SIGHUP);
	ui_timer(1500, hard_kill, dv);
}

static void finished(Dev *dv, int status)
{
	ui_timer_cancel(hard_kill, dv);
	ui_timer_cancel(reap, dv);
	if (dv->fd >= 0) {   /* (it ended with its output still open: what's left read) */
		char buf[65536];
		ssize_t r;
		for (int k = 0; k < 16 && (r = read(dv->fd, buf, sizeof buf)) > 0; k++)
			out_feed(dv, dv->pane, buf, (size_t)r);
		ui_unwatch(dv->fd);
		close(dv->fd);
		dv->fd = -1;
	}
	dv->pid = 0;
	Out *o = &dv->out[dv->pane];
	if (o->open && o->n) {
		o->open = 0;
		parse_line(dv, dv->pane, o->n - 1);
	}
	double t = since(&dv->t0);
	int code = status >= 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	int sig = status >= 0 && WIFSIGNALED(status) ? WTERMSIG(status) : 0;
	char secs[32], line[400];
	i18n_number(secs, sizeof secs, t, 1);   /* (with the language's decimal separator: 0,4 s) */
	if (dv->what == DEV_RUN) {
		if (dv->killed)
			snprintf(line, sizeof line, _("The program was stopped (%s s)."), secs);
		else if (sig)
			snprintf(line, sizeof line, _("The program ended with signal %d (%s s)."), sig, secs);
		else
			snprintf(line, sizeof line, _("The program ended with exit code %d (%s s)."), code, secs);
		out_put(o, line, !dv->killed && code == 0 ? OL_GOOD : OL_BAD);
		snprintf(dv->status, sizeof dv->status, "%.299s", line);
		dv->input->disabled = 1;
		if (dv->uw->focus == dv->input)   /* (the box can't be typed in now: back to the text) */
			dv->uw->focus = view_widget(np_view(dv->uw));
	} else {
		char errs[64], warns[64];
		snprintf(errs, sizeof errs, P_("%d error", "%d errors", dv->nerr), dv->nerr);
		snprintf(warns, sizeof warns, P_("%d warning", "%d warnings", dv->nwarn), dv->nwarn);
		int ok = !dv->killed && code == 0;
		if (dv->killed)
			snprintf(line, sizeof line, _("Stopped (%s s)."), secs);
		else if (ok)
			snprintf(line, sizeof line, dv->what == DEV_BUILD ? _("Build finished: %s, %s (%s s).") :
			                                                    _("Compilation finished: %s, %s (%s s)."), errs, warns, secs);
		else
			snprintf(line, sizeof line, dv->what == DEV_BUILD ? _("Build failed: %s, %s (%s s).") :
			                                                    _("Compilation failed: %s, %s (%s s)."), errs, warns, secs);
		if (dv->ndiags && !dv->killed) {
			size_t l = strlen(line);
			snprintf(line + l, sizeof line - l, " %s", _("Double-click a line to go to it."));
		}
		out_put(o, line, ok ? OL_GOOD : OL_BAD);
		/* the status bar: what was built, and its size */
		struct stat st;
		if (ok && dv->what == DEV_BUILD && *dv->built && stat(dv->built, &st) == 0 && S_ISREG(st.st_mode)) {
			snprintf(dv->status, sizeof dv->status, _("Built: %s (%ld KB)"), path_name(dv->built),
			         (long)((st.st_size + 1023) / 1024));
		} else
			snprintf(dv->status, sizeof dv->status, "%.299s", line);
		if (dv->nerr || dv->nwarn)   /* (the problems: in the margins, and listed) */
			dv->bottom->value = dv->bottom->value == 2 ? 2 : 0;
	}
	problems_fill(dv);
	marks_update(dv);
	band_update(dv);
	np_doc_changed(dv->uw);
	ui_redraw(dv->uw);
}

/* the command run: through the shell, in the file's folder. Compile and Build: its output on a pipe, nothing to
   read; Run: on a terminal of its own (programs talk to one as they would to a person: what they print comes as
   they print it, a prompt included), what's typed in the box below sent to it */
static void start(Dev *dv, int what, const char *cmd, const char *path)
{
	int pane = what == DEV_RUN;
	Out *o = &dv->out[pane];
	out_clear(o);
	diags_clear(dv);   /* (Problems: what the last command found) */
	problems_fill(dv);
	marks_update(dv);
	dir_of(path, dv->dir, sizeof dv->dir);
	char line[1200];
	snprintf(line, sizeof line, "$ %.1190s", cmd);
	out_put(o, line, OL_CMD);
	*dv->built = 0;
	if (what == DEV_BUILD) {   /* (what Build makes, by the default commands: the file's name without its extension) */
		char base[PATH_MAX];
		snprintf(base, sizeof base, "%s", path);
		char *dot = strrchr(base, '.'), *sl = strrchr(base, '/');
		if (dot && (!sl || dot > sl)) {   /* (a file without one, a Makefile, isn't what it makes) */
			*dot = 0;
			snprintf(dv->built, sizeof dv->built, "%s", base);
		}
	}
	int fds[2] = {-1, -1}, master = -1;
	char slave_name[128] = "";
	if (what == DEV_RUN) {
		master = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
		if (master < 0 || grantpt(master) || unlockpt(master) || ptsname_r(master, slave_name, sizeof slave_name)) {
			if (master >= 0)
				close(master);
			out_put(o, strerror(errno), OL_BAD);
			return;
		}
	} else if (pipe2(fds, O_CLOEXEC)) {
		out_put(o, strerror(errno), OL_BAD);
		return;
	}
	pid_t pid = fork();
	if (pid < 0) {
		out_put(o, strerror(errno), OL_BAD);
		if (master >= 0)
			close(master);
		if (fds[0] >= 0)
			close(fds[0]), close(fds[1]);
		return;
	}
	if (pid == 0) {
		setsid();
		signal(SIGPIPE, SIG_DFL);
		if (what == DEV_RUN) {
			int sl = open(slave_name, O_RDWR);
			if (sl < 0)
				_exit(127);
			ioctl(sl, TIOCSCTTY, 0);
			struct termios t;
			if (tcgetattr(sl, &t) == 0) {   /* (what's typed is shown by us; lines go out as they are) */
				t.c_lflag &= ~(tcflag_t)(ECHO | ECHOE | ECHOK | ECHONL);
				t.c_oflag &= ~(tcflag_t)OPOST;
				tcsetattr(sl, TCSANOW, &t);
			}
			struct winsize ws = {.ws_row = 24, .ws_col = 100};
			ioctl(sl, TIOCSWINSZ, &ws);
			dup2(sl, 0), dup2(sl, 1), dup2(sl, 2);
			if (sl > 2)
				close(sl);
			setenv("TERM", "dumb", 1);
		} else {
			int nul = open("/dev/null", O_RDONLY);
			if (nul >= 0)
				dup2(nul, 0);
			dup2(fds[1], 1), dup2(fds[1], 2);
		}
		setenv("PYTHONUNBUFFERED", "1", 1);
		if (chdir(dv->dir) != 0)
			_exit(126);
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
	if (what == DEV_RUN)
		dv->fd = master;
	else {
		close(fds[1]);
		dv->fd = fds[0];
	}
	fcntl(dv->fd, F_SETFL, fcntl(dv->fd, F_GETFL) | O_NONBLOCK);
	dv->pid = pid, dv->what = what, dv->pane = pane, dv->killed = 0;
	clock_gettime(CLOCK_MONOTONIC, &dv->t0);
	if (ui_watch(dv->fd, readable, dv) < 0) {   /* (no room to watch it: read when it ends) */
		ui_timer(40, reap, dv);
	}
	snprintf(dv->status, sizeof dv->status, "%s", what == DEV_RUN ? _("Running...") : what == DEV_BUILD ? _("Building...") : _("Compiling..."));
	if (!dc.pane) {
		dc.pane = 1;
		dev_save_settings();
		np_relayout(dv->uw);
	}
	dv->bottom->value = pane;
	if (what == DEV_RUN) {
		dv->input->disabled = 0;
		ui_set_text(dv->input, "");
		dv->uw->focus = dv->input;
	}
	band_update(dv);
	np_doc_changed(dv->uw);
	ui_redraw(dv->uw);
}

void input_sent(Widget *w)
{
	Dev *dv = dev_of(w->win);
	if (!dv || dv->pid <= 0 || dv->what != DEV_RUN || dv->fd < 0)
		return;
	char buf[600];
	int n = snprintf(buf, sizeof buf, "%s\n", w->text);
	if (n > (int)sizeof buf - 1)
		n = (int)sizeof buf - 1;
	Out *o = &dv->out[1];
	/* (what was typed shown where it went: after a prompt left open, on its line) */
	if (o->open && o->n) {
		OLine *l = &o->l[o->n - 1];
		size_t a = strlen(l->s), b = strlen(w->text);
		char *ns = realloc(l->s, a + b + 1);
		if (ns) {
			memcpy(ns + a, w->text, b + 1);
			l->s = ns;
		}
		o->open = 0;
		ui_damage(o->w);
	} else
		out_put(o, w->text, OL_INPUT);
	for (ssize_t done = 0; done < n;) {
		ssize_t r = write(dv->fd, buf + done, (size_t)(n - done));
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			break;
		done += r;
	}
	ui_set_text(w, "");
	ui_damage(w);
}

/* Compile, Build, Run: the document saved first (when that's the setting), then its command */
typedef struct { Dev *dv; int what; } Pending;
static Pending pending;

static void saved_now(int ok, void *arg)
{
	(void)arg;
	Dev *dv = pending.dv;
	pending.dv = NULL;
	if (!ok || !dv)
		return;
	Doc *d = np_doc(dv->uw);
	if (!d || !*d->path || !dev_can(dv, pending.what))   /* (saved as something else that has no such command) */
		return;
	char cmd[4096];
	expand(doc_cmd(d, pending.what), d->path, cmd, sizeof cmd);
	start(dv, pending.what, cmd, d->path);
}

void run_go(Dev *dv, int what)
{
	Doc *d = np_doc(dv->uw);
	if (!dev_can(dv, what))
		return;
	if (!*d->path && !dc.save_first) {
		ui_message(_("Notepad"), _("Save the file first: its commands run in its folder."));
		return;
	}
	pending.dv = dv, pending.what = what;
	if (dc.save_first || !*d->path)
		np_save_then(dv->uw, saved_now, NULL);
	else
		saved_now(1, NULL);
}

/* (its window closing: its program goes with it) */
void run_forget(Dev *dv)
{
	ui_timer_cancel(reap, dv);
	ui_timer_cancel(hard_kill, dv);
	if (dv->pid > 0) {   /* (its program goes with its window) */
		kill(-dv->pid, SIGKILL);
		while (waitpid(dv->pid, NULL, 0) < 0 && errno == EINTR)
			;
	}
	if (dv->fd >= 0) {
		ui_unwatch(dv->fd);
		close(dv->fd);
	}
	if (pending.dv == dv)
		pending.dv = NULL;
}
