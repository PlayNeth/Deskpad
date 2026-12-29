/* The changes themselves, in a window that shows them going: pacman's through pkexec deskpad-packages-helper
 * (one password for the lot), the AUR's through yay as the user, its pacman part through the same helper
 * (deskpad-packages-sudo is yay's "sudo").
 *
 * Runs on a PTY so pacman and yay flush interactive prompts at once: routine "Proceed with installation?"
 * prompts are confirmed automatically, while replacements, conflicts, PGP keys, and provider/selection
 * questions pop up a Windows 2000 dialog so the user decides. When a transaction fails (e.g. a file conflict
 * or manual intervention), an Open in Terminal button runs the command interactively in a terminal. */
#define _GNU_SOURCE
#include "programs.h"
#include "mime.h"
#include "sys.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#define LOG_MAX 400

static UiWindow *win;
static struct { UiWindow *win; Widget *now, *bar, *log, *term; } page;   /* (run_in's) */
static Widget *what_l, *now_l, *bar, *log_w, *term_b, *close_b;
static char *log_lines[LOG_MAX];
static int nlog, restart, then_aur, ok_all;
static void (*then_fn)(int ok);
static int going_on;   /* (one thing after another: the page's list of what's said goes on too) */

/* the running PTY child */
static pid_t child_pid = -1;
static int pty_fd = -1;
static int child_status = -1;
static char cur_line[1024];
static size_t cur_len;
static int prompt_armed;
static char term_cmd[1024];   /* (equivalent command for Open in Terminal on failure) */

/* interactive prompt window (Yes/No or choice) */
static UiWindow *pwin;
static Widget *p_edit, *p_list;
static int p_answered, p_is_yn;
static char p_choices[64][256];
static int p_nchoices;

int run_busy(void)
{
	return child_pid > 0 || pty_fd >= 0;
}

static void log_add(const char *s)
{
	if (nlog == LOG_MAX) {
		free(log_lines[0]);
		memmove(log_lines, log_lines + 1, sizeof *log_lines * (LOG_MAX - 1));
		nlog--;
	}
	log_lines[nlog] = strdup(s);
	if (log_lines[nlog])
		nlog++;
	if (log_w) {
		ui_set_items(log_w, (const char *const *)log_lines, nlog);
		ui_list_show(log_w, nlog - 1);
		ui_damage(log_w);
	}
}

static void log_clear(void)
{
	for (int i = 0; i < nlog; i++)
		free(log_lines[i]);
	nlog = 0;
}

static void prompt_timer(void *arg);

static void prompt_close(void)
{
	ui_timer_cancel(prompt_timer, NULL);
	prompt_armed = 0;
	if (pwin) {
		p_answered = 1;
		ui_close(pwin);
	}
}

static void pty_send(const char *reply)
{
	if (pty_fd < 0)
		return;
	char msg[280];
	snprintf(msg, sizeof msg, "> %s", reply);
	size_t ml = strlen(msg);
	while (ml && (msg[ml - 1] == '\n' || msg[ml - 1] == '\r'))
		msg[--ml] = 0;
	log_add(msg);
	size_t n = strlen(reply), off = 0;
	while (off < n) {
		ssize_t w = write(pty_fd, reply + off, n - off);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			break;
		off += (size_t)w;
	}
}

/* ---------- interactive prompt dialogs ---------- */

static void p_gone(UiWindow *uw)
{
	(void)uw;
	int send_default = !p_answered && pty_fd >= 0;
	pwin = NULL;
	p_edit = p_list = NULL;
	if (send_default)   /* (closed with X/Esc: send the safe default) */
		pty_send(p_is_yn ? "n\n" : "\n");
}

static void yn_yes(Widget *w)
{
	p_answered = 1;
	ui_close(w->win);
	pty_send("y\n");
}

static void yn_no(Widget *w)
{
	p_answered = 1;
	ui_close(w->win);
	pty_send("n\n");
}

static void choice_ok(Widget *w)
{
	char out[520];
	const char *t = p_edit ? p_edit->text : "";
	while (*t == ' ' || *t == '\t')
		t++;
	snprintf(out, sizeof out, "%.512s\n", t);
	p_answered = 1;
	ui_close(w->win);
	pty_send(out);
}

static void choice_cancel(Widget *w)
{
	p_answered = 1;
	ui_close(w->win);
	pty_send("\n");
}

static void choice_picked(Widget *w)
{
	if (!p_edit || w->value < 0 || w->value >= p_nchoices)
		return;
	const char *s = p_choices[w->value];
	while (*s == ' ' || *s == '\t')
		s++;
	/* ("1) foo" or "1 extra/foo": extract the leading number into the box) */
	char num[32];
	size_t k = 0;
	while (isdigit((unsigned char)s[k]) && k + 1 < sizeof num)
		num[k] = s[k], k++;
	num[k] = 0;
	if (k) {
		ui_set_text(p_edit, num);
		ui_damage(p_edit);
	}
}

static void show_yn_prompt(const char *prompt, int default_yes)
{
	prompt_close();
	p_answered = 0;
	p_is_yn = 1;
	/* gather up to 3 useful preceding context lines from the log (conflicts, replacement notes) */
	char body[1600] = "";
	int start = nlog > 4 ? nlog - 4 : 0;
	for (int i = start; i < nlog; i++) {
		const char *ln = log_lines[i];
		if (!*ln || !strcmp(ln, prompt))
			continue;
		if (!strncmp(ln, "::", 2) || strstr(ln, "conflict") || strstr(ln, "Replace") ||
		    strstr(ln, "replace") || strstr(ln, "warning:") || strstr(ln, "Import")) {
			size_t bl = strlen(body);
			snprintf(body + bl, sizeof body - bl, "%s\n", ln);
		}
	}
	size_t bl = strlen(body);
	snprintf(body + bl, sizeof body - bl, "%s%s", bl ? "\n" : "", prompt);

	int W = 460, H = 220;
	pwin = ui_window(_("Package Manager Question"), W, H, 1);
	if (!pwin) {
		pty_send(default_yes ? "y\n" : "n\n");
		return;
	}
	ui_window_icon_named(pwin, "deskpad-programs");
	pwin->on_destroy = p_gone;
	Widget *ic = ui_add(pwin, UI_ICON, 14, 14, 32, 32, "");
	int warn = strstr(body, "conflict") != NULL || !default_yes;
	snprintf(ic->icon_name, sizeof ic->icon_name, "%s", warn ? "dialog-warning" : "dialog-question");
	ic->icon_size = 32;
	ui_add(pwin, UI_LABEL, 58, 14, W - 72, H - 64, body);
	Widget *by = ui_add(pwin, UI_BUTTON, W - 12 - 75 * 2 - 6, H - 35, 75, 23, _("Yes"));
	by->on_change = yn_yes;
	by->is_default = default_yes;
	Widget *bn = ui_add(pwin, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("No"));
	bn->on_change = yn_no;
	bn->is_default = !default_yes;
	bn->is_cancel = 1;
	pwin->focus = default_yes ? by : bn;
	ui_show(pwin);
}

static void show_choice_prompt(const char *prompt)
{
	prompt_close();
	p_answered = 0;
	p_is_yn = 0;
	p_nchoices = 0;

	/* collect recent context / option lines from the log (including "There are N providers" above ":: Repository") */
	int start = nlog - 1;
	while (start > 0 && nlog - start < 24 && strncmp(log_lines[start], "::", 2) != 0)
		start--;
	if (start > 0 && !strncmp(log_lines[start], ":: Repository", 13) && !strncmp(log_lines[start - 1], "::", 2))
		start--;
	if (start < 0)
		start = 0;
	for (int i = start; i < nlog && p_nchoices < 64; i++) {
		const char *ln = log_lines[i];
		if (*ln && strcmp(ln, prompt) != 0)
			snprintf(p_choices[p_nchoices++], sizeof p_choices[0], "%s", ln);
	}

	int W = 480, H = 310;
	pwin = ui_window(_("Choose an Option"), W, H, 1);
	if (!pwin) {
		pty_send("\n");
		return;
	}
	ui_window_icon_named(pwin, "deskpad-programs");
	pwin->on_destroy = p_gone;
	ui_add(pwin, UI_LABEL, 12, 12, W - 24, 30, prompt);
	p_list = ui_add(pwin, UI_LIST, 12, 46, W - 24, 165, "");
	p_list->view = UI_VIEW_PLAIN;
	const char *ptrs[64];
	for (int i = 0; i < p_nchoices; i++)
		ptrs[i] = p_choices[i];
	ui_set_items(p_list, ptrs, p_nchoices);
	p_list->on_change = choice_picked;
	p_list->on_activate = choice_ok;
	ui_add(pwin, UI_LABEL, 12, 222, W - 24, 16, _("Your answer (leave blank for the default):"));
	p_edit = ui_add(pwin, UI_EDIT, 12, 240, W - 24, 21, "");
	p_edit->on_activate = choice_ok;
	Widget *bo = ui_add(pwin, UI_BUTTON, W - 12 - 75 * 2 - 6, H - 35, 75, 23, _("OK"));
	bo->is_default = 1;
	bo->on_change = choice_ok;
	Widget *bc = ui_add(pwin, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Default"));
	bc->is_cancel = 1;
	bc->on_change = choice_cancel;
	pwin->focus = p_edit;
	ui_show(pwin);
}

static int is_routine_proceed(const char *s)
{
	return strstr(s, "Proceed with installation?") != NULL ||
	       strstr(s, "Proceed with download?") != NULL ||
	       strstr(s, "Do you want to remove these packages?") != NULL ||
	       strstr(s, "Proceed with removal?") != NULL;
}

static void check_prompt_now(void)
{
	if (pwin || pty_fd < 0 || !cur_len)
		return;
	char s[1024];
	snprintf(s, sizeof s, "%.*s", (int)cur_len, cur_line);
	pkgdb_strip_color(s);
	size_t l = strlen(s);
	while (l && (s[l - 1] == ' ' || s[l - 1] == '\t' || s[l - 1] == '\r'))
		s[--l] = 0;
	if (!l)
		return;

	/* Yes/No prompt: "... [Y/n]" or "... [y/N]" */
	if (l >= 5 && (!strcmp(s + l - 5, "[Y/n]") || !strcmp(s + l - 5, "[y/N]"))) {
		int def_yes = s[l - 4] == 'Y';
		log_add(s);
		cur_len = 0;
		if (def_yes && is_routine_proceed(s)) {
			pty_send("y\n");
			return;
		}
		show_yn_prompt(s, def_yes);
		return;
	}
	/* Selection prompt: "Enter a number (default=1):", "Enter a selection (default=all):",
	 * or yay's "==> Packages to cleanBuild?" / "==> Diffs to show?" / "==> ..." ending with "==> " */
	int is_choice = strstr(s, "Enter a number") != NULL ||
	                strstr(s, "Enter a selection") != NULL ||
	                (strstr(s, "(default=") != NULL && s[l - 1] == ':') ||
	                !strcmp(s, "==>");
	if (is_choice) {
		if (strcmp(s, "==>") != 0)
			log_add(s);
		const char *label = !strcmp(s, "==>") && nlog > 0 ? log_lines[nlog - 1] : s;
		cur_len = 0;
		show_choice_prompt(label);
	}
}

static void prompt_timer(void *arg)
{
	(void)arg;
	prompt_armed = 0;
	check_prompt_now();
}

/* ---------- line parsing and progress ---------- */

/* The bar. pacman counts several things as it goes, each from one: the keys and files it checks first, then the
 * packages it installs, then the hooks it runs after. Shown as they come, the bar would fill and empty three
 * times over. So it's one bar: while how long isn't known (downloading, checking, building) the blocks go round,
 * at an even pace; the packages fill it to nine tenths; the hooks afterwards fill the rest. It never goes back. */
enum { BAR_MAX = 1000, BAR_PACKAGES = 900 };
static int ops_seen;   /* the packages have begun to be installed (what's counted after them is the hooks) */

static void spin(void *arg)
{
	(void)arg;
	if (!bar || !run_busy())
		return;
	if (bar->max == 0) {
		bar->value++;
		ui_damage(bar);
	}
	ui_timer(90, spin, NULL);
}

static void bar_at(int value)
{
	if (bar->max != BAR_MAX)
		bar->max = BAR_MAX, bar->value = 0;
	if (value > bar->value)
		bar->value = value > BAR_MAX ? BAR_MAX : value;
	ui_damage(bar);
}

/* a line of pacman's (or yay's): kept, and what it says about how far it's got */
static void on_line(const char *line)
{
	char s[1024];
	snprintf(s, sizeof s, "%s", line);
	pkgdb_strip_color(s);
	for (char *c = s; *c; c++)
		if (*c == '\r' || *c == '\t')
			*c = ' ';
	size_t l = strlen(s);
	while (l && s[l - 1] == ' ')
		s[--l] = 0;
	if (!*s)
		return;
	log_add(s);
	if (!now_l || !bar)
		return;
	int i, n;
	char verb[32], name[200];
	const char *p = s + strspn(s, " ");
	if (sscanf(p, "(%d/%d) %31s %199s", &i, &n, verb, name) == 4 && n > 0) {
		char t[300];
		int op = !strcmp(verb, "installing") || !strcmp(verb, "upgrading") || !strcmp(verb, "removing") ||
		         !strcmp(verb, "reinstalling") || !strcmp(verb, "downgrading");
		if (!strcmp(verb, "installing"))
			snprintf(t, sizeof t, _("Installing %s"), name);
		else if (!strcmp(verb, "upgrading"))
			snprintf(t, sizeof t, _("Updating %s"), name);
		else if (!strcmp(verb, "removing"))
			snprintf(t, sizeof t, _("Removing %s"), name);
		else if (!strcmp(verb, "reinstalling") || !strcmp(verb, "downgrading"))
			snprintf(t, sizeof t, _("Installing %s"), name);
		else if (ops_seen)
			snprintf(t, sizeof t, _("Finishing (%d of %d)"), i, n);
		else
			snprintf(t, sizeof t, _("Getting ready (%d of %d)"), i, n);
		ui_set_text(now_l, t);
		ui_damage(now_l);
		if (op) {
			ops_seen = 1;
			bar_at((int)((long long)BAR_PACKAGES * i / n));
		} else if (ops_seen)
			bar_at(BAR_PACKAGES + (int)((long long)(BAR_MAX - BAR_PACKAGES) * i / n));
		if ((!strcmp(verb, "upgrading") || !strcmp(verb, "installing")) && pkgdb_needs_restart(name))
			restart = 1;
		return;
	}
	if (!strncmp(p, ":: Retrieving packages", 22) || !strncmp(p, ":: Synchronizing", 16))
		ui_set_text(now_l, _("Downloading..."));
	else if (!strncmp(p, "==> Making package", 18) || !strncmp(p, "==> Starting build", 18))
		ui_set_text(now_l, _("Building from its source..."));
	else if (strstr(p, "Cloning") || strstr(p, "Downloading PKGBUILD"))
		ui_set_text(now_l, _("Downloading the build files..."));
	else
		return;
	ui_damage(now_l);
	if (bar->max != 0)   /* (another lot begins, an AUR package after the repositories': going round again) */
		bar->max = 0, bar->value = 0;
	ops_seen = 0;
	ui_damage(bar);
}

static void closed(UiWindow *uw)
{
	if (run_busy())
		return;   /* (not while it's going: pacman can't be stopped halfway safely) */
	ui_close(uw);
}

static void gone(UiWindow *uw)
{
	(void)uw;
	prompt_close();
	win = NULL;
	what_l = now_l = bar = log_w = term_b = close_b = NULL;
	log_clear();
}

static void open_terminal(Widget *w);

void run_in(UiWindow *uw, Widget *now, Widget *b, Widget *log, Widget *term)
{
	page.win = uw, page.now = now, page.bar = b, page.log = log, page.term = term;
	term->disabled = 1;
	term->on_change = open_terminal;
}

static void close_clicked(Widget *w)
{
	closed(w->win);
}

static void open_terminal(Widget *w)
{
	(void)w;
	if (!*term_cmd)
		return;
	char term[1024], shcmd[2200];
	mime_terminal(term, sizeof term);
	snprintf(shcmd, sizeof shcmd,
	         "exec %s -e sh -c '%s; echo; printf \"%%s\" \"Press Enter to close...\"; read _'",
	         term, term_cmd);
	sys_spawn((char *const[]){"/bin/sh", "-c", shcmd, NULL});
}

static char **aur_argv(int upgrade, const char *const *names, int n)
{
	char **argv = calloc((size_t)n + 24, sizeof *argv);
	if (!argv)
		return NULL;
	char sudo[PATH_MAX];
	const char *dir = getenv("DESKPAD_HELPER_DIR");
	snprintf(sudo, sizeof sudo, "%s/deskpad-packages-sudo", dir && *dir ? dir : DESKPAD_LIBDIR);
	/* (no --noconfirm: replacements, conflicts and provider choices are asked interactively;
	 * diff/edit already skipped since Add/Remove Programs shows the PKGBUILD before starting) */
	const char *fixed[] = {"yay", upgrade ? "-Sua" : "-S", "--aur", "--answerdiff", "None",
	                       "--answerclean", "None", "--answeredit", "None", "--removemake", "--batchinstall",
	                       "--sudo", sudo};
	int k = 0;
	for (size_t i = 0; i < sizeof fixed / sizeof *fixed; i++)
		argv[k++] = strdup(fixed[i]);
	if (!upgrade) {
		argv[k++] = strdup("--");
		for (int i = 0; i < n; i++)
			argv[k++] = strdup(names[i]);
	}
	for (int i = 0; i < k; i++)
		if (!argv[i]) {
			argv_free(argv);
			return NULL;
		}
	return argv;
}

static char **helper_argv(const char *cmd, const char *const *names, int n)
{
	char **argv = calloc((size_t)n + 4, sizeof *argv);
	if (!argv)
		return NULL;
	int k = 0;
	if (geteuid() != 0)
		argv[k++] = strdup("pkexec");
	argv[k++] = strdup(pkgdb_helper());
	argv[k++] = strdup(cmd);
	for (int i = 0; i < n; i++)
		argv[k++] = strdup(names[i]);
	for (int i = 0; i < k; i++)
		if (!argv[i]) {
			argv_free(argv);
			return NULL;
		}
	return argv;
}

static void build_term_cmd(int what, const char *const *names, int n)
{
	*term_cmd = 0;
	const char *prefix = what == RUN_REMOVE ? "sudo pacman -Rns --"
	                   : what == RUN_UPGRADE ? "sudo pacman -Syu"
	                   : what == RUN_AUR_INSTALL ? "yay -S --aur --"
	                   : what == RUN_AUR_UPGRADE ? "yay -Sua --aur"
	                   : what == RUN_CLEAN_CACHE ? (pkgdb_has("paccache") ? "sudo paccache -rk2; sudo paccache -ruk0"
	                                                                     : "sudo pacman -Sc")
	                   : "sudo pacman -S --needed --";
	size_t off = (size_t)snprintf(term_cmd, sizeof term_cmd, "%s", prefix);
	if (off >= sizeof term_cmd)
		off = sizeof term_cmd - 1;
	for (int i = 0; i < n && off + 4 < sizeof term_cmd; i++) {
		/* (package names are validated ASCII; only copy safe characters into the shell command) */
		int safe = *names[i] != 0;
		for (const char *c = names[i]; *c && safe; c++)
			if (!isalnum((unsigned char)*c) && !strchr("@._+-", *c))
				safe = 0;
		if (safe) {
			int k = snprintf(term_cmd + off, sizeof term_cmd - off, " %s", names[i]);
			if (k <= 0 || (size_t)k >= sizeof term_cmd - off)
				break;
			off += (size_t)k;
		}
	}
}

static void pty_finish(void);
static void start_pty(char **argv);

static void pty_readable(void *arg)
{
	(void)arg;
	char buf[4096];
	for (;;) {
		ssize_t r = read(pty_fd, buf, sizeof buf);
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			break;
		if (r <= 0) {   /* (EIO on Linux PTY when slave closes: child exited) */
			if (cur_len) {
				cur_line[cur_len] = 0;
				on_line(cur_line);
				cur_len = 0;
			}
			pty_finish();
			return;
		}
		for (ssize_t i = 0; i < r; i++) {
			char c = buf[i];
			if (c == '\n' || c == '\r') {
				if (cur_len) {
					cur_line[cur_len] = 0;
					on_line(cur_line);
					cur_len = 0;
				}
			} else if (cur_len + 1 < sizeof cur_line)
				cur_line[cur_len++] = c;
		}
	}
	if (cur_len && !prompt_armed) {
		prompt_armed = 1;
		ui_timer(120, prompt_timer, NULL);
	}
}

static void pty_finish(void)
{
	prompt_close();
	if (pty_fd >= 0) {
		ui_unwatch(pty_fd);
		close(pty_fd);
		pty_fd = -1;
	}
	int st = 0, ran = 0;
	if (child_pid > 0) {
		ran = 1;
		while (waitpid(child_pid, &st, 0) < 0 && errno == EINTR)
			;
		child_pid = -1;
	}
	child_status = ran && WIFEXITED(st) ? WEXITSTATUS(st) : -1;
	int ok = child_status == 0;
	ok_all = ok_all && ok;
	if (ok && then_aur) {   /* (the repositories' updates done: now the AUR's) */
		then_aur = 0;
		log_add("");
		build_term_cmd(RUN_AUR_UPGRADE, NULL, 0);
		if (what_l)
			ui_set_text(what_l, _("Updating the programs from the AUR. They're built on this computer, which can "
			                      "take a while."));
		start_pty(aur_argv(1, NULL, 0));
		return;
	}
	if (!win)
		return;
	const char *t;
	if (ok)
		t = restart ? _("Done. Restart the computer to finish: the system itself was updated.") : _("Done.");
	else if (child_status == 126 || child_status == 127)
		t = _("Nothing was changed: that needs an administrator's password.");
	else
		t = _("It didn't work. What went wrong is in the details below.");
	ui_set_text(now_l, t);
	bar->max = 1, bar->value = ok;
	int by_hand = !ok && child_status != 126 && child_status != 127 && *term_cmd;   /* (worth trying in a terminal) */
	if (close_b)
		close_b->disabled = 0, term_b->hidden = !by_hand;
	else
		term_b->disabled = !by_hand;
	ui_redraw(win);
	if (then_fn) {
		going_on = 1;
		then_fn(ok_all);
		going_on = 0;
	}
}

static void start_pty(char **argv)
{
	cur_len = 0;
	child_status = -1;
	if (!argv) {
		pty_finish();
		return;
	}
	int master = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
	char sname[128] = "";
	if (master < 0 || grantpt(master) != 0 || unlockpt(master) != 0 || ptsname_r(master, sname, sizeof sname) != 0) {
		if (master >= 0)
			close(master);
		argv_free(argv);
		pty_finish();
		return;
	}
	int slave = open(sname, O_RDWR | O_NOCTTY | O_CLOEXEC);
	if (slave < 0) {
		close(master);
		argv_free(argv);
		pty_finish();
		return;
	}
	/* (disable local echo so replies we write don't come back doubled; keep normal output newline handling) */
	struct termios tio;
	if (tcgetattr(slave, &tio) == 0) {
		tio.c_lflag &= ~(tcflag_t)ECHO;
		tcsetattr(slave, TCSANOW, &tio);
	}
	struct winsize ws = {.ws_row = 24, .ws_col = 120};
	ioctl(slave, TIOCSWINSZ, &ws);

	pid_t pid = fork();
	if (pid < 0) {
		close(slave);
		close(master);
		argv_free(argv);
		pty_finish();
		return;
	}
	if (pid == 0) {
		setsid();
		ioctl(slave, TIOCSCTTY, 0);
		signal(SIGPIPE, SIG_DFL);
		dup2(slave, 0);
		dup2(slave, 1);
		dup2(slave, 2);
		close(slave);
		close(master);
		setenv("LC_ALL", "C.UTF-8", 1);
		setenv("LANGUAGE", "C", 1);
		setenv("TERM", "dumb", 1);
		if (chdir("/") != 0)
			_exit(126);
		execvp(argv[0], argv);
		fprintf(stderr, "%s: %s\n", argv[0], strerror(errno));
		_exit(127);
	}
	close(slave);
	argv_free(argv);
	fcntl(master, F_SETFL, fcntl(master, F_GETFL) | O_NONBLOCK);
	child_pid = pid;
	pty_fd = master;
	ui_watch(pty_fd, pty_readable, NULL);
}

static void run_what(int what, const char *const *names, int n)
{
	ui_timer_cancel(spin, NULL);
	ui_timer(90, spin, NULL);
	char **argv;
	switch (what) {
	case RUN_REMOVE: argv = helper_argv("remove", names, n); break;
	case RUN_UPGRADE: argv = helper_argv("upgrade", NULL, 0); break;
	case RUN_AUR_INSTALL: argv = aur_argv(0, names, n); break;
	case RUN_AUR_UPGRADE: argv = aur_argv(1, NULL, 0); break;
	case RUN_CLEAN_CACHE: argv = helper_argv("clean-cache", NULL, 0); break;
	default: argv = helper_argv("install", names, n); break;
	}
	start_pty(argv);
}

void run_start(int what, const char *const *names, int n, const char *title, int also_aur, void (*then)(int ok))
{
	if (run_busy())
		return;
	if (win && win != page.win)   /* (the last one's window, done but still open: it makes way) */
		ui_close(win);
	if (win && (title || !going_on))   /* (or it was on the page) */
		gone(win);
	then_fn = then;
	restart = 0, ok_all = 1;
	then_aur = what == RUN_UPGRADE && also_aur;
	build_term_cmd(what, names, n);
	ops_seen = 0;
	if (!title && page.win) {
		win = page.win;
		now_l = page.now, bar = page.bar, log_w = page.log, term_b = page.term;
		ui_set_text(now_l, _("Starting..."));
		bar->max = bar->value = 0;
		term_b->disabled = 1;
		if (!nlog)
			ui_set_items(log_w, NULL, 0);
		ui_redraw(win);
		run_what(what, names, n);
		return;
	}
	if (page.win)   /* (the command it'd open is this one's from here on) */
		page.term->disabled = 1;
	int W = 470, H = 360;
	win = ui_window(title ? title : _("Add/Remove Programs"), W, H, 1);
	if (!win)
		return;
	ui_window_icon_named(win, "deskpad-programs");
	win->on_close = closed;
	win->on_destroy = gone;
	Widget *ic = ui_add(win, UI_ICON, 12, 12, 32, 32, "");
	snprintf(ic->icon_name, sizeof ic->icon_name, "%s",
	         what == RUN_REMOVE ? "edit-delete"
	         : what == RUN_UPGRADE || what == RUN_AUR_UPGRADE ? "deskpad-programs-update"
	         : what == RUN_CLEAN_CACHE ? "deskpad-cleanup"
	         : "deskpad-programs");
	ic->icon_size = 32;
	const char *intro;
	switch (what) {
	case RUN_REMOVE: intro = _("Removing the program, and what was installed only for it."); break;
	case RUN_UPGRADE: intro = _("Installing the updates. You can keep working while they go in."); break;
	case RUN_AUR_INSTALL:
	case RUN_AUR_UPGRADE:
		intro = _("Building from the AUR on this computer, then installing. This can take a while.");
		break;
	case RUN_CLEAN_CACHE:
		intro = _("Cleaning old package files from pacman's cache.");
		break;
	default: intro = _("Installing, with what it needs. You can keep working while it goes in."); break;
	}
	what_l = ui_add(win, UI_LABEL, 56, 14, W - 68, 30, intro);
	Widget *g = ui_add(win, UI_GROUP, 12, 54, W - 24, 70, _("Progress"));
	(void)g;
	now_l = ui_add(win, UI_LABEL, 24, 74, W - 48, 16, _("Starting..."));
	now_l->clip = 1;
	bar = ui_add(win, UI_PROGRESS, 24, 94, W - 48, 18, "");
	bar->max = 0;
	ui_add(win, UI_LABEL, 12, 134, W - 24, 16, _("Details:"));
	log_w = ui_add(win, UI_LIST, 12, 152, W - 24, H - 152 - 45, "");
	log_w->view = UI_VIEW_PLAIN;
	term_b = ui_add(win, UI_BUTTON, 12, H - 35, 130, 23, _("Open in Terminal"));
	term_b->hidden = 1;
	term_b->on_change = open_terminal;
	close_b = ui_add(win, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Close"));
	close_b->disabled = 1;
	close_b->is_default = 1;
	close_b->on_change = close_clicked;
	ui_show(win);
	run_what(what, names, n);
}

/* ---------- the AUR: its build script, read before it's built ---------- */

static UiWindow *rv;
static Widget *rv_list, *rv_ok;
static char rv_name[128];
static void (*rv_go)(const char *name);
static Job *rv_job;

static void rv_gone(UiWindow *uw)
{
	(void)uw;
	rv = NULL;
	if (rv_job)
		job_cancel(rv_job);
}

static void rv_install(Widget *w)
{
	char name[128];
	snprintf(name, sizeof name, "%s", rv_name);
	void (*go)(const char *) = rv_go;
	ui_close(w->win);
	if (go)
		go(name);
}

static void rv_cancel(Widget *w)
{
	ui_close(w->win);
}

static void rv_got(int ok, const char *out, void *arg)
{
	(void)arg;
	rv_job = NULL;
	if (!rv)
		return;
	/* (its lines, each tab four spaces: the script's indents kept) */
	size_t len = ok && out ? strlen(out) : 0;
	char *copy = malloc(len * 4 + 1);
	const char *none[1], **lines = NULL;
	int n = 0, most = 1;
	if (copy) {
		size_t o = 0;
		for (size_t i = 0; i < len; i++)
			if (out[i] == '\t')
				memcpy(copy + o, "    ", 4), o += 4;
			else
				copy[o++] = out[i];
		copy[o] = 0;
		for (const char *c = copy; (c = strchr(c, '\n')); c++)
			most++;
		lines = malloc((size_t)most * sizeof *lines);   /* (all of them: what isn't shown would be run unseen) */
	}
	for (char *rest = lines ? copy : NULL, *ln; (ln = pkgdb_line(&rest));) {
		pkgdb_strip_color(ln);
		lines[n++] = ln;
	}
	if (!ok || !n) {
		none[0] = _("The build script couldn't be downloaded.");
		ui_set_items(rv_list, none, 1);
	} else {
		rv_ok->disabled = 0;
		ui_set_items(rv_list, lines, n);
	}
	free(lines);
	free(copy);
	ui_redraw(rv);
}

int aur_reviewing(void) { return rv != NULL; }

void aur_review(const char *name, void (*go)(const char *name))
{
	if (rv || run_busy())
		return;
	snprintf(rv_name, sizeof rv_name, "%s", name);
	rv_go = go;
	int W = 520, H = 440;
	char title[200];
	snprintf(title, sizeof title, _("Install %s from the AUR"), name);
	rv = ui_window(title, W, H, 1);
	if (!rv)
		return;
	ui_window_icon_named(rv, "deskpad-programs");
	rv->on_destroy = rv_gone;
	Widget *ic = ui_add(rv, UI_ICON, 12, 12, 32, 32, "");
	snprintf(ic->icon_name, sizeof ic->icon_name, "dialog-warning");
	ic->icon_size = 32;
	ui_add(rv, UI_LABEL, 56, 12, W - 68, 44,
	       _("Programs in the AUR are made by its users and aren't checked by Arch. This is the script that builds "
	         "it: it runs on your computer, so install it only if you trust where it comes from."));
	rv_list = ui_add(rv, UI_LIST, 12, 60, W - 24, H - 60 - 45, "");
	rv_list->view = UI_VIEW_PLAIN;
	const char *wait[] = {_("Downloading the build script...")};
	ui_set_items(rv_list, wait, 1);
	rv_ok = ui_add(rv, UI_BUTTON, W - 12 - 75 - 6 - 75, H - 35, 75, 23, _("Install"));
	rv_ok->disabled = 1;
	rv_ok->on_change = rv_install;
	Widget *c = ui_add(rv, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1;
	c->is_default = 1;
	c->on_change = rv_cancel;
	ui_show(rv);
	char **argv = pkgdb_argv((const char *const[]){"yay", "-Gp", "--", name, NULL});
	rv_job = argv ? job_run(argv, "/", NULL, 1, NULL, rv_got, NULL) : NULL;
	if (!rv_job)
		rv_got(0, "", NULL);
}
