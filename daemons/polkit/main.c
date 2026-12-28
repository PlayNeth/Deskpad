/* deskpad-polkit: the password prompt for polkit (an authentication agent), so that pkexec, mounting a disk,
 * changing the date or a user, and Deskpad's own helpers can ask for an administrator's password without
 * lxpolkit or polkit-gnome. Deskpad starts it with the session.
 *
 * It registers with polkitd for this login session; polkitd calls BeginAuthentication when a program needs
 * permission, and the dialog asks for a password. The password itself is checked by polkit's own helper,
 * polkit-agent-helper-1 (through its socket, /run/polkit/agent-helper.socket, when polkit has one; else run
 * setuid): it's told the user and the cookie, then talks PAM's conversation a line at a time
 * ("PAM_PROMPT_ECHO_OFF Password:", "PAM_TEXT_INFO ...", "SUCCESS", "FAILURE"), and tells polkitd itself.
 *
 * DESKPAD_POLKIT_HELPER: another helper to run (for testing). */
#define _GNU_SOURCE
#include "bus.h"
#include "i18n.h"
#include "ui.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#define AUTH "org.freedesktop.PolicyKit1"
#define AUTH_PATH "/org/freedesktop/PolicyKit1/Authority"
#define AUTH_IFACE "org.freedesktop.PolicyKit1.Authority"
#define AGENT_PATH "/org/deskpad/PolicyKit1/AuthenticationAgent"
#define AGENT_IFACE "org.freedesktop.PolicyKit1.AuthenticationAgent"
#define SOCKET "/run/polkit/agent-helper.socket"
#define MAX_USERS 32
#define DW 400
#define DH 252

/* a request from polkitd: answered once the password is right, or it's cancelled */
typedef struct Req {
	sd_bus_message *call;
	char action[256], message[512], icon[128], cookie[256], details[1024];
	char users[MAX_USERS][LOGIN_NAME_MAX];   /* (any login whole: a cut one is another user's) */
	int nusers;
	struct Req *next;
} Req;

static Req *queue, *cur;
static UiWindow *dlg;
static Widget *who, *pw, *pw_label, *status, *ok;
static int helper_fd = -1, prompted, tries_unprompted;
static long long keys_from;     /* (when typing begins to count: see m_cancel) */
static int asked, sent, said;   /* (this helper has asked something, been answered, said something of its own) */
static pid_t helper_pid;
static char line_buf[2048];
static size_t line_len;

static void show_next(void);
static void start_helper(void);

/* ---------- the helper ---------- */

/* helpers told to go, collected once they have (until then their pids are still theirs) */
static pid_t going[64];
static int ngoing;

static void collect(void *arg)
{
	(void)arg;
	for (int i = 0; i < ngoing; i++)
		if (waitpid(going[i], NULL, WNOHANG) != 0)
			going[i--] = going[--ngoing];
	if (ngoing)
		ui_timer(500, collect, NULL);
}

static void stop_helper(void)
{
	if (helper_fd >= 0) {
		ui_unwatch(helper_fd);
		close(helper_fd);   /* (it's root's when setuid: closing its pipe is what ends it) */
		helper_fd = -1;
	}
	if (helper_pid > 0) {
		kill(helper_pid, SIGTERM);   /* (not collected yet: it's ours still, whatever it's doing) */
		if (waitpid(helper_pid, NULL, WNOHANG) == 0) {
			if (ngoing < LEN(going))   /* (no room: never collected, rather than waited for with everything stopped) */
				going[ngoing++] = helper_pid;
			ui_timer_cancel(collect, NULL);
			ui_timer(500, collect, NULL);
		}
	}
	helper_pid = 0;
	line_len = 0;
	prompted = asked = sent = said = 0;
}

static const char *helper_path(void)
{
	static const char *const paths[] = {"/usr/lib/polkit-1/polkit-agent-helper-1", "/usr/libexec/polkit-agent-helper-1",
	                                    "/usr/lib/policykit-1/polkit-agent-helper-1",
	                                    "/usr/libexec/polkit-1/polkit-agent-helper-1"};
	const char *env = getenv("DESKPAD_POLKIT_HELPER");
	if (env && *env)
		return env;
	for (size_t i = 0; i < sizeof paths / sizeof *paths; i++)
		if (access(paths[i], X_OK) == 0)
			return paths[i];
	return NULL;
}

static int write_all(int fd, const char *s, size_t n)
{
	while (n) {
		ssize_t k = write(fd, s, n);
		if (k < 0 && errno == EINTR)
			continue;
		if (k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			struct pollfd p = {.fd = fd, .events = POLLOUT};
			if (poll(&p, 1, 5000) <= 0)
				return -1;
			continue;
		}
		if (k <= 0)
			return -1;
		s += k, n -= (size_t)k;
	}
	return 0;
}

/* polkit's socket (polkit 126 and later, with systemd): the user and the cookie, a line each */
static int helper_socket(const char *user)
{
	if (getenv("DESKPAD_POLKIT_HELPER") || access(SOCKET, F_OK) != 0)
		return -1;
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	snprintf(a.sun_path, sizeof a.sun_path, "%s", SOCKET);
	if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof a) < 0 || write_all(fd, user, strlen(user)) ||
	    write_all(fd, "\n", 1) || write_all(fd, cur->cookie, strlen(cur->cookie)) || write_all(fd, "\n", 1)) {
		if (fd >= 0)
			close(fd);
		return -1;
	}
	return fd;
}

/* the setuid helper: the user as its argument, the cookie on its input; one socket pair for both ways */
static int helper_spawn(const char *user)
{
	const char *path = helper_path();
	int sv[2];
	if (!path || socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) < 0)
		return -1;
	pid_t pid = fork();
	if (pid < 0) {
		close(sv[0]), close(sv[1]);
		return -1;
	}
	if (pid == 0) {
		dup2(sv[1], 0);
		dup2(sv[1], 1);
		closefrom(3);   /* (the X connection and the bus aren't the helper's business) */
		execl(path, path, user, (char *)NULL);
		_exit(127);
	}
	close(sv[1]);
	helper_pid = pid;
	if (write_all(sv[0], cur->cookie, strlen(cur->cookie)) || write_all(sv[0], "\n", 1)) {
		close(sv[0]);
		return -1;
	}
	return sv[0];
}

static void set_status(const char *text)
{
	if (status) {
		ui_set_text(status, text);
		ui_damage(status);
	}
}

/* the helper's text: C escapes undone (newer helpers escape what PAM says) */
static void unescape(char *s)
{
	char *o = s;
	for (; *s; s++) {
		if (*s != '\\' || !s[1]) {
			*o++ = *s;
			continue;
		}
		s++;
		switch (*s) {
		case 'n': *o++ = '\n'; break;
		case 't': *o++ = '\t'; break;
		default:
			if (*s >= '0' && *s <= '7') {
				int v = 0, k = 0;
				while (k < 3 && *s >= '0' && *s <= '7')
					v = v * 8 + (*s++ - '0'), k++;
				s--;
				*o++ = (char)v;
			} else
				*o++ = *s;
		}
	}
	*o = 0;
}

static void finish(int granted);

static void let_type(void *arg)
{
	(void)arg;
	ui_timer_cancel(let_type, NULL);
	if (!dlg || !prompted)
		return;
	long long wait = keys_from - now_ms();
	if (wait > 0)
		ui_timer((int)wait, let_type, NULL);
	else {
		pw->disabled = ok->disabled = 0;
		dlg->focus = pw;
	}
	ui_redraw(dlg);
}

static void failed(const char *why)
{
	int reason = said && !asked;   /* (turned down before it was asked for anything: what PAM said is why) */
	stop_helper();
	if (!dlg)
		return;
	if (!reason)
		set_status(why);
	explicit_bzero(pw->text, sizeof pw->text);   /* (all of it: a new text is only written over its start) */
	ui_set_text(pw, "");
	if (++tries_unprompted >= 3) {   /* (it never got as far as asking: it can't be run, unless it's said why) */
		if (!reason)
			set_status(_("The password can't be checked: polkit's helper (polkit-agent-helper-1) couldn't be run."));
		pw->disabled = ok->disabled = 1;
		ui_redraw(dlg);
		return;
	}
	start_helper();
}

static void helper_line(char *l)
{
	unescape(l);
	if (!strncmp(l, "PAM_PROMPT_ECHO_OFF ", 20) || !strncmp(l, "PAM_PROMPT_ECHO_ON ", 19)) {
		int echo = l[17] == 'N';   /* (ECHO_ON: what's typed is shown) */
		char *text = l + (echo ? 19 : 20);
		size_t n = strlen(text);
		while (n && text[n - 1] == ' ')
			text[--n] = 0;
		/* ("Password:" is said in the user's language; another question, as PAM asks it) */
		ui_set_text(pw_label, !strcasecmp(text, "Password:") || !*text ? _("Password:") : text);
		pw->password = !echo;
		if (sent == 1)   /* (a second question: the first's "Checking..." is over) */
			set_status("");
		sent = 0;
		prompted = asked = 1;
		tries_unprompted = 0;
		let_type(NULL);
	} else if (!strncmp(l, "PAM_ERROR_MSG ", 14) || !strncmp(l, "PAM_TEXT_INFO ", 14)) {
		set_status(l + 14);   /* (a fingerprint reader asking for a finger, an account that's locked...) */
		said |= l[14] != 0;
		sent = sent ? 2 : 0;   /* (and it stays for a question that comes with it) */
	} else if (!strcmp(l, "SUCCESS"))
		finish(1);
	else if (!strcmp(l, "FAILURE"))
		failed(_("That password didn't work. Try again."));
}

static void helper_readable(void *arg)
{
	(void)arg;
	ssize_t k = read(helper_fd, line_buf + line_len, sizeof line_buf - 1 - line_len);
	if (k <= 0) {
		if (k < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
			return;
		failed(prompted || sent ? _("That password didn't work. Try again.") : "");
		return;
	}
	line_len += (size_t)k;
	line_buf[line_len] = 0;
	char *nl;
	while (helper_fd >= 0 && (nl = memchr(line_buf, '\n', line_len))) {
		*nl = 0;
		char l[sizeof line_buf];
		memcpy(l, line_buf, (size_t)(nl - line_buf) + 1);
		line_len -= (size_t)(nl + 1 - line_buf);
		memmove(line_buf, nl + 1, line_len);
		line_buf[line_len] = 0;
		helper_line(l);   /* (may stop the helper, or start the next) */
	}
	if (line_len == sizeof line_buf - 1)
		line_len = 0;   /* (a line longer than any PAM says: dropped) */
}

static void start_helper(void)
{
	stop_helper();
	if (!cur || !dlg || who->value < 0 || who->value >= cur->nusers)
		return;
	pw->disabled = ok->disabled = 1;
	const char *user = cur->users[who->value];
	helper_fd = helper_socket(user);
	if (helper_fd < 0)
		helper_fd = helper_spawn(user);
	if (helper_fd < 0) {
		failed("");
		return;
	}
	fcntl(helper_fd, F_SETFL, fcntl(helper_fd, F_GETFL) | O_NONBLOCK);
	ui_watch(helper_fd, helper_readable, NULL);
	ui_redraw(dlg);
}

/* ---------- the dialog ---------- */

static void send_password(Widget *wd)
{
	(void)wd;
	if (helper_fd < 0 || !prompted || pw->disabled)
		return;
	size_t n = strlen(pw->text);
	int bad = write_all(helper_fd, pw->text, n) || write_all(helper_fd, "\n", 1);
	explicit_bzero(pw->text, sizeof pw->text);
	pw->caret = 0;
	prompted = 0, sent = 1;
	pw->disabled = ok->disabled = 1;
	set_status(_("Checking..."));
	ui_redraw(dlg);
	if (bad)
		failed(_("That password didn't work. Try again."));
}

static void reply_cancelled(Req *r)
{
	sd_bus_reply_method_errorf(r->call, "org.freedesktop.PolicyKit1.Error.Cancelled", "The authentication was cancelled");
	bus_kick();
}

static void req_free(Req *r)
{
	sd_bus_message_unref(r->call);
	free(r);
}

static void dlg_gone(UiWindow *uw)
{
	(void)uw;
	dlg = NULL;
	who = pw = pw_label = status = ok = NULL;
}

static void close_dialog(void)
{
	stop_helper();
	if (dlg) {
		explicit_bzero(pw->text, sizeof pw->text);
		ui_close(dlg);   /* (its on_destroy forgets it) */
	}
}

static void finish(int granted)
{
	Req *r = cur;
	cur = NULL;
	close_dialog();
	if (r) {
		if (granted) {
			sd_bus_reply_method_return(r->call, "");
			bus_kick();
		} else
			reply_cancelled(r);
		req_free(r);
	}
	show_next();
}

static void cancel(Widget *wd)
{
	(void)wd;
	finish(0);
}

static void cancel_window(UiWindow *uw)
{
	(void)uw;
	finish(0);
}

static void user_changed(Widget *wd)
{
	(void)wd;
	set_status("");
	explicit_bzero(pw->text, sizeof pw->text);   /* (typed for the user before: not the next one's) */
	ui_set_text(pw, "");
	tries_unprompted = 0;
	start_helper();
}

static void details(Widget *wd)
{
	(void)wd;
	if (!cur)
		return;
	char t[1536];
	snprintf(t, sizeof t, _("Action: %s"), cur->action);
	if (*cur->details) {
		size_t n = strlen(t);
		snprintf(t + n, sizeof t - n, "\n\n%s", cur->details);
	}
	ui_message(_("Details"), t);
}

/* a user as the list shows them: "Full Name (login)" */
static void user_label(const char *login, char *out, size_t n)
{
	struct passwd *p = getpwnam(login);
	char full[128] = "";
	if (p && p->pw_gecos)
		snprintf(full, sizeof full, "%.*s", (int)strcspn(p->pw_gecos, ","), p->pw_gecos);
	if (*full && strcmp(full, login))
		snprintf(out, n, "%s (%s)", full, login);
	else
		snprintf(out, n, "%s", login);
}

/* somebody still typing as a prompt takes another's place: its keys count once they've stopped */
static int key_down(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw, (void)sym, (void)state;
	long long now = now_ms();
	if (now < keys_from && keys_from < now + 700)
		keys_from = now + 700;
	return 0;
}

static void show_next(void)
{
	if (cur || !queue)
		return;
	cur = queue;
	queue = queue->next;
	cur->next = NULL;
	tries_unprompted = 0;
	dlg = ui_window(_("Authentication Required"), DW, DH, 1);
	if (!dlg) {
		finish(0);
		return;
	}
	ui_window_icon_named(dlg, "dialog-password");
	dlg->on_destroy = dlg_gone;
	dlg->on_close = cancel_window;
	dlg->on_key = key_down;
	Widget *ic = ui_add(dlg, UI_ICON, 14, 14, 32, 32, "");
	snprintf(ic->icon_name, sizeof ic->icon_name, "%s", "dialog-password");
	ui_add(dlg, UI_LABEL, 60, 14, DW - 74, 44, cur->message)->value = 1;
	ui_add(dlg, UI_LABEL, 60, 62, DW - 74, 30,
	       _("A program wants to do something that needs permission. Type the password of one of these users to "
	         "allow it."));
	int uw = ui_text_w(_("User name:"), 0) + 4;   /* (as wide as the wider's words; the boxes after them) */
	if (ui_text_w(_("Password:"), 0) + 4 > uw)
		uw = ui_text_w(_("Password:"), 0) + 4;
	uw = uw < 80 ? 80 : uw;
	ui_add(dlg, UI_LABEL, 60, 108, uw, 16, _("User name:"));
	who = ui_add(dlg, UI_COMBO, 64 + uw, 104, DW - 78 - uw, 21, "");
	const char *labels[MAX_USERS];
	char names[MAX_USERS][200];
	int me = -1;
	uid_t uid = getuid();
	for (int i = 0; i < cur->nusers; i++) {
		user_label(cur->users[i], names[i], sizeof names[i]);
		labels[i] = names[i];
		struct passwd *p = getpwnam(cur->users[i]);
		if (p && p->pw_uid == uid)
			me = i;
	}
	ui_set_items(who, labels, cur->nusers);
	who->value = me >= 0 ? me : 0;   /* (yourself when you can: an administrator's own password) */
	who->disabled = cur->nusers < 2;
	who->on_change = user_changed;
	pw_label = ui_add(dlg, UI_LABEL, 60, 138, uw, 16, _("Password:"));
	pw = ui_add(dlg, UI_EDIT, 64 + uw, 134, DW - 78 - uw, 21, "");
	pw->password = 1;
	pw->on_activate = send_password;
	status = ui_add(dlg, UI_LABEL, 60, 166, DW - 74, 30, "");
	Widget *d = ui_add(dlg, UI_BUTTON, 14, DH - 37, 75, 23, _("Details..."));
	d->on_change = details;
	ok = ui_add(dlg, UI_BUTTON, DW - 14 - 75 - 6 - 75, DH - 37, 75, 23, _("OK"));
	ok->is_default = 1;
	ok->on_change = send_password;
	Widget *c = ui_add(dlg, UI_BUTTON, DW - 14 - 75, DH - 37, 75, 23, _("Cancel"));
	c->is_cancel = 1;
	c->on_change = cancel;
	dlg->focus = pw;
	start_helper();
	ui_show(dlg);
	XRaiseWindow(ui_display(), dlg->xwin);
}

/* ---------- the bus ---------- */

/* the users who may answer: each one named, and each group's members */
static void add_user(Req *r, const char *name)
{
	if (!name || !*name || r->nusers == MAX_USERS || strlen(name) >= sizeof r->users[0])
		return;
	for (int i = 0; i < r->nusers; i++)
		if (!strcmp(r->users[i], name))
			return;
	snprintf(r->users[r->nusers++], sizeof r->users[0], "%s", name);
}

static void add_group(Req *r, gid_t gid)
{
	struct group *g = getgrgid(gid);
	if (!g)
		return;
	for (char **m = g->gr_mem; m && *m; m++)
		add_user(r, *m);
	struct passwd *p;   /* (and those whose own group it is) */
	setpwent();
	while ((p = getpwent()))
		if (p->pw_gid == gid)
			add_user(r, p->pw_name);
	endpwent();
}

static int read_identities(sd_bus_message *m, Req *r)
{
	int k = sd_bus_message_enter_container(m, 'a', "(sa{sv})");
	if (k <= 0)
		return k;
	while (sd_bus_message_enter_container(m, 'r', "sa{sv}") > 0) {
		const char *kind;
		uint32_t id = 0;
		int have = 0;
		if (sd_bus_message_read(m, "s", &kind) < 0 || sd_bus_message_enter_container(m, 'a', "{sv}") < 0)
			return -EINVAL;
		while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
			const char *key, *contents;
			char t;
			if (sd_bus_message_read(m, "s", &key) < 0 || sd_bus_message_peek_type(m, &t, &contents) < 0)
				return -EINVAL;
			if ((!strcmp(key, "uid") || !strcmp(key, "gid")) && (!strcmp(contents, "u") || !strcmp(contents, "i"))) {
				sd_bus_message_read(m, "v", contents, &id);   /* (u and i alike: 32 bits) */
				have = 1;
			} else
				sd_bus_message_skip(m, "v");
			sd_bus_message_exit_container(m);
		}
		sd_bus_message_exit_container(m);
		sd_bus_message_exit_container(m);
		if (!have)
			continue;
		if (!strcmp(kind, "unix-user")) {
			struct passwd *p = getpwuid((uid_t)id);
			if (p)
				add_user(r, p->pw_name);
		} else if (!strcmp(kind, "unix-group"))
			add_group(r, (gid_t)id);
	}
	sd_bus_message_exit_container(m);
	return 1;
}

/* from polkitd itself (the system bus's rules say so too, but nothing else here may ask or cancel) */
static int from_polkit(sd_bus_message *m)
{
	const char *sender = sd_bus_message_get_sender(m), *owner = NULL;
	sd_bus_message *r = NULL;
	int ok = sender &&
	         sd_bus_call_method(sd_bus_message_get_bus(m), "org.freedesktop.DBus", "/org/freedesktop/DBus",
	                            "org.freedesktop.DBus", "GetNameOwner", NULL, &r, "s", AUTH) >= 0 &&
	         sd_bus_message_read(r, "s", &owner) > 0 && !strcmp(owner, sender);
	sd_bus_message_unref(r);
	return ok;
}

static int m_begin(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud;
	if (!from_polkit(m))
		return sd_bus_error_set(err, SD_BUS_ERROR_ACCESS_DENIED, "Only polkit may ask");
	const char *action, *message, *icon, *cookie;
	Req *r = calloc(1, sizeof *r);
	if (!r)
		return -ENOMEM;
	int k = sd_bus_message_read(m, "sss", &action, &message, &icon);
	if (k >= 0 && (k = sd_bus_message_enter_container(m, 'a', "{ss}")) >= 0) {
		const char *key, *value;
		size_t n = 0;
		while (sd_bus_message_read(m, "{ss}", &key, &value) > 0)
			if (n < sizeof r->details)
				n += (size_t)snprintf(r->details + n, sizeof r->details - n, "%s%s: %s", n ? "\n" : "", key, value);
		sd_bus_message_exit_container(m);
	}
	if (k >= 0)
		k = sd_bus_message_read(m, "s", &cookie);
	if (k >= 0)
		k = read_identities(m, r);
	if (k < 0) {
		free(r);
		return sd_bus_error_set(err, SD_BUS_ERROR_INVALID_ARGS, "Bad arguments");
	}
	if (!r->nusers) {
		free(r);
		return sd_bus_error_set(err, "org.freedesktop.PolicyKit1.Error.Failed", "No user here can answer");
	}
	snprintf(r->action, sizeof r->action, "%s", action);
	snprintf(r->message, sizeof r->message, "%s", message);
	snprintf(r->icon, sizeof r->icon, "%s", icon);
	snprintf(r->cookie, sizeof r->cookie, "%s", cookie);
	r->call = sd_bus_message_ref(m);
	Req **p = &queue;
	while (*p)
		p = &(*p)->next;
	*p = r;
	show_next();
	return 1;   /* (answered later: when it's done) */
}

static int m_cancel(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud;
	if (!from_polkit(m))
		return sd_bus_error_set(err, SD_BUS_ERROR_ACCESS_DENIED, "Only polkit may cancel");
	const char *cookie;
	int k = sd_bus_message_read(m, "s", &cookie);
	if (k < 0)
		return k;
	if (cur && !strcmp(cur->cookie, cookie)) {
		keys_from = now_ms() + 1000;   /* (the next one comes up in its place: what's typed just then was for this one) */
		finish(0);
	} else
		for (Req **p = &queue; *p; p = &(*p)->next)
			if (!strcmp((*p)->cookie, cookie)) {
				Req *r = *p;
				*p = r->next;
				reply_cancelled(r);
				req_free(r);
				break;
			}
	return sd_bus_reply_method_return(m, "");
}

static const sd_bus_vtable vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("BeginAuthentication", "sssa{ss}sa(sa{sv})", "", m_begin, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("CancelAuthentication", "s", "", m_cancel, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END};

/* this login session (else this process: then only what it starts itself asks here) */
static int append_subject(sd_bus_message *m)
{
	char *session = NULL;
	const char *env = getenv("XDG_SESSION_ID");
#ifdef DESKPAD_SD_LOGIN
	if (sd_pid_get_session(0, &session) < 0)
		session = NULL;
#endif
	if (session || (env && *env && (session = strdup(env)))) {
		int k = sd_bus_message_append(m, "(sa{sv})", "unix-session", 1, "session-id", "s", session);
		free(session);
		return k;
	}
	unsigned long long start = 0;
	FILE *f = fopen("/proc/self/stat", "r");
	char buf[1024];
	if (f && fgets(buf, sizeof buf, f)) {
		char *p = strrchr(buf, ')');
		for (int field = 2; p && field < 22; field++)
			p = strchr(p + 1, ' ');
		if (p)
			start = strtoull(p + 1, NULL, 10);
	}
	if (f)
		fclose(f);
	return sd_bus_message_append(m, "(sa{sv})", "unix-process", 2, "pid", "u", (uint32_t)getpid(), "start-time", "t",
	                             (uint64_t)start);
}

static int registered(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	const sd_bus_error *e = sd_bus_message_get_error(m);
	if (e)
		fprintf(stderr, "deskpad-polkit: couldn't register with polkit: %s\n", e->message ? e->message : e->name);
	return 0;
}

/* (wait: for the answer, at the start; else it comes when it comes, the dialogs going on meanwhile) */
static int register_agent(int wait)
{
	sd_bus *b = bus_system();
	sd_bus_message *m = NULL, *reply = NULL;
	sd_bus_error e = SD_BUS_ERROR_NULL;
	if (!b || sd_bus_message_new_method_call(b, &m, AUTH, AUTH_PATH, AUTH_IFACE, "RegisterAuthenticationAgent") < 0)
		return -1;
	const char *lang = getenv("LC_ALL");
	if (!lang || !*lang)
		lang = getenv("LC_MESSAGES");
	if (!lang || !*lang)
		lang = getenv("LANG");
	int k = append_subject(m);
	if (k >= 0)
		k = sd_bus_message_append(m, "ss", lang && *lang ? lang : "C", AGENT_PATH);
	if (k >= 0 && !wait) {
		k = sd_bus_call_async(b, NULL, m, registered, NULL, 0);
		sd_bus_message_unref(m);
		bus_kick();
		return k < 0 ? -1 : 0;
	}
	if (k >= 0)
		k = sd_bus_call(b, m, 0, &e, &reply);
	if (k < 0)
		fprintf(stderr, "deskpad-polkit: couldn't register with polkit: %s\n", e.message ? e.message : strerror(-k));
	sd_bus_error_free(&e);
	sd_bus_message_unref(m);
	sd_bus_message_unref(reply);
	return k < 0 ? -1 : 0;
}

/* polkitd gone: with it, all it had asked; a new one: registered with again */
static void authority_changed(int here, void *ud)
{
	(void)ud;
	if (here) {
		register_agent(0);
		return;
	}
	while (queue) {
		Req *r = queue;
		queue = r->next;
		req_free(r);
	}
	if (cur)
		finish(0);
}

int main(int argc, char **argv)
{
	(void)argc, (void)argv;
	signal(SIGPIPE, SIG_IGN);
	signal(SIGCHLD, SIG_DFL);   /* (not ignored, even if what started us did: PAM's modules wait for what they start) */
	ui_set_class("deskpad-polkit");
	if (ui_init()) {
		fprintf(stderr, "deskpad-polkit: can't open the display\n");
		return 1;
	}
	Display *dpy = ui_display();
	Atom me = XInternAtom(dpy, "_DESKPAD_POLKIT", False);
	if (XGetSelectionOwner(dpy, me) != None)
		return 0;   /* (one is running already) */
	UiWindow *owner = ui_window("deskpad-polkit", 10, 10, 1);
	if (!owner)
		return 1;
	XSetSelectionOwner(dpy, me, owner->xwin, CurrentTime);
	sd_bus *b = bus_system();
	if (!b) {
		fprintf(stderr, "deskpad-polkit: no system bus\n");
		return 1;
	}
	if (sd_bus_add_object_vtable(b, NULL, AGENT_PATH, AGENT_IFACE, vtable, NULL) < 0)
		return 1;
	bus_on_owner(AUTH, authority_changed, NULL);
	if (register_agent(1) < 0)
		return 1;   /* (another agent has this session already, or there's no polkit) */
	bus_kick();
	ui_run();
	return 0;
}
