/* NetworkManager's secret agent: when a connection needs a password it doesn't keep (asked for every time, a
 * wrong one to type again, a VPN's), NetworkManager asks the agents of the user's session; this one asks in a
 * dialog. A VPN's questions come from its plugin's auth dialog, run in its "external UI" mode (it says what to
 * ask; Deskpad asks it), as GNOME's shell does; without one, the password the plugin's hints name.
 * Passwords are kept by NetworkManager (when the connection says so) and nowhere else: SaveSecrets and
 * DeleteSecrets have nothing to do.
 * A wireless network's key said to be wrong is often right: after a suspend, or with a weak signal, the
 * connection fails before the key's been checked, and NetworkManager takes it for a wrong one. So the first time
 * in a while, the key it keeps is given back to try again: without asking when the user has just started that
 * connection here, else in the dialog's box, given only on Connect. If that fails too, the key is asked for.
 * The agent answers NetworkManager alone. */
#define _GNU_SOURCE
#include "conn.h"
#include "sys.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define AGENT_PATH NM_PATH "/SecretAgent"
#define AGENT_IFACE NM ".SecretAgent"
#define ERR_CANCELED AGENT_IFACE ".UserCanceled"
#define ERR_NO_SECRETS AGENT_IFACE ".NoSecrets"

enum { F_ALLOW_INTERACTION = 1, F_REQUEST_NEW = 2 };

/* what's being asked: the request, kept to be answered once the dialog is */
typedef struct {
	sd_bus_message *msg;
	char path[128], setting[64];
	int vpn;
	int n;
	char keys[FORM_MAX][64], labels[FORM_MAX][96];
	char fixed[8][2][256];   /* (a VPN's answers that weren't asked: given as they came) */
	int nfixed;
	UiWindow *win;
	sd_bus_slot *fetch;   /* (the kept key being fetched, to try it again) */
	char title[96], intro[500], what[200];
	char prefill[256];    /* (the kept key, in the dialog's box: given only if the user says Connect) */
} Ask;

static Ask *asking;

/* ---------- who's asking ---------- */

/* whether a call comes from that daemon itself (its unique name: kept, and asked for again when it isn't the
   caller's, as after the daemon started again); the agents answer no one else */
int from_daemon(sd_bus_message *m, const char *name)
{
	static struct { const char *name; char owner[64]; } known[] = {
	    {NM, ""}, {"net.connman.iwd", ""}, {"org.bluez", ""}};
	const char *sender = sd_bus_message_get_sender(m), *u = NULL;
	sd_bus *b = bus_system();
	for (size_t i = 0; sender && b && i < sizeof known / sizeof *known; i++) {
		if (strcmp(known[i].name, name))
			continue;
		if (strcmp(known[i].owner, sender)) {
			sd_bus_creds *c = NULL;
			known[i].owner[0] = 0;
			if (sd_bus_get_name_creds(b, name, SD_BUS_CREDS_UNIQUE_NAME, &c) >= 0 &&
			    sd_bus_creds_get_unique_name(c, &u) >= 0)
				snprintf(known[i].owner, sizeof known[i].owner, "%s", u);
			sd_bus_creds_unref(c);
		}
		return !strcmp(known[i].owner, sender);
	}
	return 0;
}

static void finish(Ask *a)
{
	if (asking == a)
		asking = NULL;
	sd_bus_slot_unref(a->fetch);
	sd_bus_message_unref(a->msg);
	explicit_bzero(a, sizeof *a);
	free(a);
	bus_kick();
}

static void reply_error(Ask *a, const char *name, const char *text)
{
	sd_bus_reply_method_errorf(a->msg, name, "%s", text);
	finish(a);
}

static void cancelled(void *arg)
{
	Ask *a = arg;
	if (a->msg)
		reply_error(a, ERR_CANCELED, "The user cancelled");
	else   /* (answered already: NetworkManager took the question back) */
		finish(a);
}

static int answered(char (*v)[FORM_LEN], int checked, void *arg)
{
	(void)checked;
	Ask *a = arg;
	sd_bus_message *r = NULL;
	a->win = NULL;
	if (sd_bus_message_new_method_return(a->msg, &r) < 0) {
		finish(a);
		return 0;
	}
	sd_bus_message_open_container(r, 'a', "{sa{sv}}");
	sd_bus_message_open_container(r, 'e', "sa{sv}");
	sd_bus_message_append(r, "s", a->setting);
	sd_bus_message_open_container(r, 'a', "{sv}");
	if (a->vpn) {   /* (a VPN's: its plugin's secrets, as one a{ss} named secrets) */
		sd_bus_message_open_container(r, 'e', "sv");
		sd_bus_message_append(r, "s", "secrets");
		sd_bus_message_open_container(r, 'v', "a{ss}");
		sd_bus_message_open_container(r, 'a', "{ss}");
		for (int i = 0; i < a->n; i++)
			sd_bus_message_append(r, "{ss}", a->keys[i], v[i]);
		for (int i = 0; i < a->nfixed; i++)
			sd_bus_message_append(r, "{ss}", a->fixed[i][0], a->fixed[i][1]);
		sd_bus_message_close_container(r);
		sd_bus_message_close_container(r);
		sd_bus_message_close_container(r);
	} else
		for (int i = 0; i < a->n; i++)
			sd_bus_message_append(r, "{sv}", a->keys[i], "s", v[i]);
	sd_bus_message_close_container(r);
	sd_bus_message_close_container(r);
	sd_bus_message_close_container(r);
	sd_bus_send(NULL, r, NULL);
	sd_bus_message_unref(r);
	/* (the form's own Cancel callback mustn't answer again: the request's done with) */
	finish(a);
	return 0;
}

static void form_cancelled(void *arg)
{
	Ask *a = arg;
	a->win = NULL;
	cancelled(a);
}

static void ask(Ask *a, const char *title, const char *intro)
{
	const char *values[FORM_MAX] = {a->prefill};
	FormSpec spec = {.title = title, .intro = intro, .intro_h = 44, .n = a->n, .width = 380, .show = 1,
	                 .values = values, .ok = _("Connect"), .cancelled = form_cancelled};
	unsigned secret = 0;
	for (int i = 0; i < a->n; i++) {
		spec.labels[i] = a->labels[i];
		secret |= 1u << i;   /* (all of them: passwords, keys, PINs) */
	}
	spec.secret = secret;
	asking = a;
	a->win = form_open(NULL, &spec, answered, a);
	explicit_bzero(a->prefill, sizeof a->prefill);   /* (the box has it now) */
	if (!a->win)
		reply_error(a, ERR_NO_SECRETS, "No dialog");
}

/* ---------- a wireless key said to be wrong: the kept one tried again first ---------- */

#define RETRY_EVERY 300   /* (seconds: once in this long a connection's kept key is tried again) */
#define CHOSEN_FOR 120    /* (seconds: a connection the user started here is still the one being made) */

static struct { char path[128]; time_t at; } chosen;

int agent_asking(void)
{
	return asking != NULL;
}

void agent_user_connects(const char *conn_path)
{
	snprintf(chosen.path, sizeof chosen.path, "%s", conn_path ? conn_path : "");
	chosen.at = time(NULL);
}

/* whether this connection's key was tried again lately (if not: it's being now) */
static int retried_lately(const char *path)
{
	static struct { char path[128]; time_t at; } done[8];
	time_t now = time(NULL);
	int oldest = 0;
	for (int i = 0; i < 8; i++) {
		if (!strcmp(done[i].path, path)) {
			if (now - done[i].at < RETRY_EVERY)
				return 1;
			done[i].at = now;
			return 0;
		}
		if (done[i].at < done[oldest].at)
			oldest = i;
	}
	snprintf(done[oldest].path, sizeof done[oldest].path, "%s", path);
	done[oldest].at = now;
	return 0;
}

static int kept_key(sd_bus_message *m, void *arg, sd_bus_error *err)
{
	(void)err;
	Ask *a = arg;
	NmConn *c = sd_bus_message_is_method_error(m, NULL) ? NULL : nmc_read(m);
	const char *key = c ? nmc_str(c, a->setting, a->keys[0], "") : "";
	/* (given back unasked only to the connection the user just started here; else it waits in the dialog) */
	if (*key && !strcmp(chosen.path, a->path) && time(NULL) - chosen.at < CHOSEN_FOR) {
		char v[FORM_MAX][FORM_LEN];
		snprintf(v[0], sizeof v[0], "%s", key);
		nmc_free(c);
		answered(v, 0, a);
		explicit_bzero(v, sizeof v);
		return 0;
	}
	if (*key) {
		snprintf(a->prefill, sizeof a->prefill, "%s", key);
		snprintf(a->intro, sizeof a->intro,
		         _("The network key for %s wasn't accepted. Click Connect to try the saved key again, or type it again."),
		         a->what);
	}
	nmc_free(c);
	ask(a, a->title, a->intro);   /* (none kept, or the user's to give: asked) */
	return 0;
}

/* asked again, as said above; else the dialog */
static void retry_or_ask(Ask *a, int flags)
{
	sd_bus *b = bus_system();
	if (!(flags & F_REQUEST_NEW) || retried_lately(a->path) || !b ||
	    sd_bus_call_method_async(b, &a->fetch, NM, a->path, NM ".Settings.Connection", "GetSecrets", kept_key, a,
	                             "s", a->setting) < 0) {
		ask(a, a->title, a->intro);
		return;
	}
	asking = a;   /* (one question at a time, this one too) */
	bus_kick();
}

/* ---------- a VPN: its plugin's auth dialog, in external UI mode ---------- */

/* the auth dialog of a service: its .name file's [GNOME] auth-dialog, if it does external UI mode */
static int auth_dialog_of(const char *service, char *out, size_t n)
{
	static const char *const dirs[] = {"/usr/lib/NetworkManager/VPN", "/etc/NetworkManager/VPN"};
	for (int k = 0; k < 2; k++) {
		DIR *d = opendir(dirs[k]);
		struct dirent *de;
		while (d && (de = readdir(d))) {
			size_t l = strlen(de->d_name);
			if (l < 6 || strcmp(de->d_name + l - 5, ".name"))
				continue;
			char p[512], line[512], svc[160] = "", dialog[400] = "";
			int ext = 0;
			snprintf(p, sizeof p, "%s/%s", dirs[k], de->d_name);
			FILE *f = fopen(p, "r");
			while (f && fgets(line, sizeof line, f)) {
				line[strcspn(line, "\r\n")] = 0;
				if (!strncmp(line, "service=", 8))
					snprintf(svc, sizeof svc, "%.159s", line + 8);
				else if (!strncmp(line, "auth-dialog=", 12))
					snprintf(dialog, sizeof dialog, "%.399s", line + 12);
				else if (!strcmp(line, "supports-external-ui-mode=true"))
					ext = 1;
			}
			if (f)
				fclose(f);
			if (!strcmp(svc, service) && *dialog && ext && access(dialog, X_OK) == 0) {
				snprintf(out, n, "%s", dialog);
				closedir(d);
				return 0;
			}
		}
		if (d)
			closedir(d);
	}
	return -1;
}

static void write_all(int fd, const char *s)
{
	size_t n = strlen(s);
	while (n) {
		ssize_t w = write(fd, s, n);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return;
		s += w, n -= (size_t)w;
	}
}

#define GIVE_MAX (2 * 64 * (1024 + 32) + 16)   /* (what put_items can write: data's and secrets' 64 each, DONE) */

/* vpn.data's or vpn.secrets' items, as the auth dialog reads them, added at k; where it ends */
static size_t put_items(char *buf, size_t k, const NmConn *c, const char *key, const char *kk, const char *vk)
{
	char items[64][1024];
	int n = nmc_map(c, "vpn", key, items, 64);
	for (int i = 0; i < n; i++) {
		char *eq = strchr(items[i], '=');
		if (!eq)
			continue;
		*eq = 0;
		int w = snprintf(buf + k, GIVE_MAX - k, "%s=%s\n%s=%s\n\n", kk, items[i], vk, eq + 1);
		if (w > 0 && (size_t)w < GIVE_MAX - k)
			k += (size_t)w;
	}
	explicit_bzero(items, sizeof items);
	return k;
}

/* an auth dialog told to go: reaped once it has (killed if it won't) */
static void reap(void *arg)
{
	pid_t pid = (pid_t)(intptr_t)arg;
	if (waitpid(pid, NULL, WNOHANG) == 0) {
		kill(pid, SIGKILL);
		ui_timer(1000, reap, arg);
	}
}

/* runs it, gives it the connection's data and secrets, and reads back what to ask (a keyfile); 0 when it did */
static int run_auth_dialog(const char *dialog, const NmConn *c, char **hints, int nhints, int flags, char *out, size_t n)
{
	int in[2], o[2];
	if (pipe2(in, O_CLOEXEC) != 0)
		return -1;
	if (pipe2(o, O_CLOEXEC) != 0) {
		close(in[0]), close(in[1]);
		return -1;
	}
	pid_t pid = fork();
	if (pid < 0) {
		close(in[0]), close(in[1]), close(o[0]), close(o[1]);
		return -1;
	}
	if (pid == 0) {
		dup2(in[0], 0);
		dup2(o[1], 1);
		char *argv[48];
		int k = 0;
		argv[k++] = (char *)dialog;
		argv[k++] = "-u", argv[k++] = (char *)nmc_str(c, "connection", "uuid", "");
		argv[k++] = "-n", argv[k++] = (char *)nmc_str(c, "connection", "id", "");
		argv[k++] = "-s", argv[k++] = (char *)nmc_str(c, "vpn", "service-type", "");
		argv[k++] = "--external-ui-mode";
		argv[k++] = "-i";
		if (flags & F_REQUEST_NEW)
			argv[k++] = "-r";
		for (int i = 0; i < nhints && k < 44; i++)
			argv[k++] = "-t", argv[k++] = hints[i];
		argv[k] = NULL;
		execv(dialog, argv);
		_exit(127);
	}
	close(in[0]), close(o[1]);   /* (SIGPIPE's ignored: main.c) */
	char *give = malloc(GIVE_MAX);
	size_t glen = 0, sent = 0, len = 0;
	if (give) {
		glen = put_items(give, 0, c, "data", "DATA_KEY", "DATA_VAL");
		glen = put_items(give, glen, c, "secrets", "SECRET_KEY", "SECRET_VAL");
		glen += (size_t)snprintf(give + glen, GIVE_MAX - glen, "DONE\n\n");
	}
	fcntl(in[1], F_SETFL, O_NONBLOCK);   /* (given as it reads: it may write first, and neither waits on the other) */
	const long long until = now_ms() + 5000;
	for (;;) {   /* (it answers at once; 5 seconds at most, so a stuck one can't hang the tray) */
		long long left = until - now_ms();
		struct pollfd p[2] = {{o[0], POLLIN, 0}, {sent < glen ? in[1] : -1, POLLOUT, 0}};
		int k = left > 0 ? poll(p, 2, (int)left) : 0;
		if (k < 0 && errno == EINTR)
			continue;
		if (k <= 0)
			break;
		if (p[1].revents) {
			ssize_t w = write(in[1], give + sent, glen - sent);
			if (w > 0)
				sent += (size_t)w;
			else if (w < 0 && errno != EAGAIN && errno != EINTR)
				sent = glen;   /* (it closed its input: it has what it wanted) */
		}
		if (!p[0].revents)
			continue;
		ssize_t r = len + 1 < n ? read(o[0], out + len, n - 1 - len) : 0;
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			break;
		len += (size_t)r;
		/* (a dialog of the old protocol waits for QUIT once it has printed: it gets it after the 5 seconds) */
	}
	out[len] = 0;
	if (give) {
		explicit_bzero(give, GIVE_MAX);
		free(give);
	}
	write_all(in[1], "QUIT\n\n");
	close(in[1]), close(o[0]);
	kill(pid, SIGTERM);
	ui_timer(1000, reap, (void *)(intptr_t)pid);   /* (a second to go; then killed) */
	return strstr(out, "[VPN Plugin UI]") ? 0 : -1;
}

/* a keyfile's value as it is: \s a space, \n a line break, \t, \r, and \\ a backslash (a password may have one) */
static char *key_value(char *s)
{
	char *o = s;
	for (const char *p = s; *p; p++) {
		if (*p == '\\' && p[1]) {
			p++;
			*o++ = *p == 's' ? ' ' : *p == 'n' ? '\n' : *p == 't' ? '\t' : *p == 'r' ? '\r' : *p;
		} else
			*o++ = *p;
	}
	*o = 0;
	return s;
}

/* the keyfile's groups: each a secret, asked (ShouldAsk) or given as it is */
static void parse_ui(Ask *a, char *kf, char *title, size_t tn, char *desc, size_t dn)
{
	char group[96] = "", label[96] = "", value[256] = "";
	int should_ask = 0, in_group = 0;
	for (char *save = NULL, *line = strtok_r(kf, "\n", &save);; line = strtok_r(NULL, "\n", &save)) {
		if (!line || line[0] == '[') {   /* (a group ends: kept) */
			if (in_group && *group) {
				if (should_ask && a->n < FORM_MAX) {
					snprintf(a->keys[a->n], sizeof a->keys[0], "%.63s", group);
					snprintf(a->labels[a->n], sizeof a->labels[0], "%s", *label ? label : group);
					a->n++;
				} else if (*value && a->nfixed < 8) {
					snprintf(a->fixed[a->nfixed][0], 256, "%s", group);
					snprintf(a->fixed[a->nfixed][1], 256, "%s", value);
					a->nfixed++;
				}
			}
			if (!line)
				break;
			char *end = strchr(line, ']');
			if (end)
				*end = 0;
			in_group = strcmp(line + 1, "VPN Plugin UI") != 0;
			snprintf(group, sizeof group, "%.95s", line + 1);
			label[0] = value[0] = 0, should_ask = 0;
			continue;
		}
		char *eq = strchr(line, '=');
		if (!eq)
			continue;
		*eq = 0;
		const char *k = line, *v = key_value(eq + 1);
		if (!in_group) {
			if (!strcmp(k, "Title"))
				snprintf(title, tn, "%s", v);
			else if (!strcmp(k, "Description"))
				snprintf(desc, dn, "%s", v);
		} else if (!strcmp(k, "Label"))
			snprintf(label, sizeof label, "%.95s", v);
		else if (!strcmp(k, "Value"))
			snprintf(value, sizeof value, "%.255s", v);
		else if (!strcmp(k, "ShouldAsk"))
			should_ask = !strcmp(v, "true");
	}
	explicit_bzero(value, sizeof value);
}

static void ask_vpn(Ask *a, const NmConn *c, char **hints, int nhints, int flags)
{
	char dialog[400], kf[8192], title[200] = "", desc[400] = "";
	a->vpn = 1;
	if (auth_dialog_of(nmc_str(c, "vpn", "service-type", ""), dialog, sizeof dialog) == 0 &&
	    run_auth_dialog(dialog, c, hints, nhints, flags, kf, sizeof kf) == 0) {
		parse_ui(a, kf, title, sizeof title, desc, sizeof desc);
		if (!a->n) {   /* (nothing to ask: what it gave is the answer) */
			char none[FORM_MAX][FORM_LEN] = {{0}};
			explicit_bzero(kf, sizeof kf);
			answered(none, 0, a);
			return;
		}
	} else {
		/* (no auth dialog: the hints' names, else the usual password) */
		for (int i = 0; i < nhints && a->n < FORM_MAX; i++)
			if (strncmp(hints[i], "x-vpn-message:", 14)) {
				snprintf(a->keys[a->n], sizeof a->keys[0], "%.63s", hints[i]);
				snprintf(a->labels[a->n++], sizeof a->labels[0], "%.80s:", hints[i]);
			}
		if (!a->n) {
			snprintf(a->keys[0], sizeof a->keys[0], "password");
			snprintf(a->labels[0], sizeof a->labels[0], "%s", _("Password:"));
			a->n = 1;
		}
	}
	explicit_bzero(kf, sizeof kf);
	char intro[500];
	if (*desc)
		snprintf(intro, sizeof intro, "%s", desc);
	else
		snprintf(intro, sizeof intro, _("The VPN connection %s needs a password to connect."),
		         nmc_str(c, "connection", "id", ""));
	ask(a, *title ? title : _("VPN Connection"), intro);
}

/* ---------- the requests ---------- */

/* a call that isn't NetworkManager's */
static int refused(sd_bus_message *m)
{
	return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_ACCESS_DENIED, "Only NetworkManager asks this agent");
}

static int get_secrets(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	if (!from_daemon(m, NM))
		return refused(m);
	NmConn *c = nmc_read(m);
	const char *path = NULL, *setting = NULL;
	char **hints = NULL;
	uint32_t flags = 0;
	if (!c || sd_bus_message_read(m, "os", &path, &setting) < 0 || sd_bus_message_read_strv(m, &hints) < 0 ||
	    sd_bus_message_read(m, "u", &flags) < 0) {
		argv_free(hints);
		nmc_free(c);
		return sd_bus_reply_method_errorf(m, ERR_NO_SECRETS, "Malformed request");
	}
	int nhints = 0;
	while (hints && hints[nhints])
		nhints++;
	Ask *a = calloc(1, sizeof *a);
	int r = 0;
	if (!a || !(flags & F_ALLOW_INTERACTION) || asking) {   /* (nothing kept to give; one question at a time) */
		r = sd_bus_reply_method_errorf(m, ERR_NO_SECRETS, "No secrets without asking");
		free(a);
		goto out;
	}
	a->msg = sd_bus_message_ref(m);
	snprintf(a->path, sizeof a->path, "%s", path);
	snprintf(a->setting, sizeof a->setting, "%s", setting);
	const char *id = nmc_str(c, "connection", "id", "");
	char intro[400], ssid[SSID_SHOWN] = "";
	NmSsid raw;
	if (nmc_ssid(c, &raw) == 0)
		nm_ssid_shown(&raw, ssid, sizeof ssid);
	const char *what = *ssid ? ssid : id;
	if (!strcmp(setting, "vpn")) {
		ask_vpn(a, c, hints, nhints, (int)flags);
		goto out;
	}
	if (!strcmp(setting, "802-11-wireless-security")) {
		const char *km = nmc_str(c, setting, "key-mgmt", "");
		const char *alg = nmc_str(c, setting, "auth-alg", "");
		if (!strcmp(km, "none")) {
			int idx = (int)nmc_int(c, setting, "wep-tx-keyidx", 0);
			snprintf(a->keys[0], sizeof a->keys[0], "wep-key%d", idx < 0 || idx > 3 ? 0 : idx);
		} else if (!strcmp(alg, "leap"))
			snprintf(a->keys[0], sizeof a->keys[0], "leap-password");
		else
			snprintf(a->keys[0], sizeof a->keys[0], "psk");
		snprintf(a->labels[0], sizeof a->labels[0], "%s", _("Network key:"));
		a->n = 1;
		snprintf(a->intro, sizeof a->intro, flags & F_REQUEST_NEW ? _("The network key for %s wasn't accepted. Type it again.")
		                                                          : _("The network %s needs a network key (a password)."), what);
		snprintf(a->title, sizeof a->title, "%s", _("Wireless Network Connection"));
		snprintf(a->what, sizeof a->what, "%s", what);
		retry_or_ask(a, (int)flags);
	} else if (!strcmp(setting, "802-1x")) {
		char eap[2][256];
		int tls = nmc_list(c, "802-1x", "eap", eap, 2) > 0 && !strcmp(eap[0], "tls");
		snprintf(a->keys[0], sizeof a->keys[0], "%s", tls ? "private-key-password" : "password");
		snprintf(a->labels[0], sizeof a->labels[0], "%s", tls ? _("Key password:") : _("Password:"));
		a->n = 1;
		snprintf(intro, sizeof intro, _("Sign in to %s as %s."), what, nmc_str(c, "802-1x", "identity", "?"));
		ask(a, _("Network Authentication"), intro);
	} else if (!strcmp(setting, "gsm") && nhints > 0 && !strcmp(hints[0], "pin")) {   /* (the SIM is locked) */
		snprintf(a->keys[0], sizeof a->keys[0], "pin");
		snprintf(a->labels[0], sizeof a->labels[0], "%s", _("SIM PIN:"));
		a->n = 1;
		snprintf(intro, sizeof intro, _("The SIM card for %s is locked. Type its PIN to unlock it."), id);
		ask(a, _("Mobile Broadband"), intro);
	} else if (!strcmp(setting, "pppoe") || !strcmp(setting, "gsm") || !strcmp(setting, "cdma")) {
		snprintf(a->keys[0], sizeof a->keys[0], "password");
		snprintf(a->labels[0], sizeof a->labels[0], "%s", _("Password:"));
		a->n = 1;
		snprintf(intro, sizeof intro, _("The connection %s needs its password."), id);
		ask(a, _("Connect"), intro);
	} else if (!strcmp(setting, "wireguard")) {
		snprintf(a->keys[0], sizeof a->keys[0], "private-key");
		snprintf(a->labels[0], sizeof a->labels[0], "%s", _("Private key:"));
		a->n = 1;
		snprintf(intro, sizeof intro, _("The WireGuard connection %s needs its private key."), id);
		ask(a, _("WireGuard VPN"), intro);
	} else {
		finish(a);
		r = sd_bus_reply_method_errorf(m, ERR_NO_SECRETS, "Not a setting Deskpad asks for");
	}
out:
	argv_free(hints);
	nmc_free(c);
	return r < 0 ? r : 1;
}

/* the question taken back: the dialog goes, unless it's still the kept key that's being fetched */
static void drop(Ask *a, const char *why)
{
	UiWindow *w = a->win;
	sd_bus_reply_method_errorf(a->msg, AGENT_IFACE ".AgentCanceled", "%s", why);
	sd_bus_message_unref(a->msg);
	a->msg = NULL;
	asking = NULL;
	if (w) {   /* (its Cancel callback finds the request answered, and frees it) */
		a->win = NULL;
		ui_close(w);
	} else
		finish(a);
}

static int cancel_get(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	if (!from_daemon(m, NM))
		return refused(m);
	const char *path = NULL, *setting = NULL;
	sd_bus_message_read(m, "os", &path, &setting);
	if (asking && path && setting && !strcmp(asking->path, path) && !strcmp(asking->setting, setting))
		drop(asking, "Canceled by NetworkManager");
	return sd_bus_reply_method_return(m, "");
}

static int nothing(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	if (!from_daemon(m, NM))
		return refused(m);
	return sd_bus_reply_method_return(m, "");
}

static const sd_bus_vtable agent_vt[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("GetSecrets", "a{sa{sv}}osasu", "a{sa{sv}}", get_secrets, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("CancelGetSecrets", "os", "", cancel_get, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("SaveSecrets", "a{sa{sv}}o", "", nothing, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("DeleteSecrets", "a{sa{sv}}o", "", nothing, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END};

static void do_register(void)
{
	/* (capability 1: VPN hints, so a plugin's own questions arrive as hints) */
	bus_call_async(NM, NM_PATH "/AgentManager", NM ".AgentManager", "RegisterWithCapabilities", NULL, NULL, "su",
	               "org.deskpad.connections", (uint32_t)1);
}

/* NetworkManager stopped: what it asked goes with it (the next one's questions would be refused while that waits).
   Started again: registered again */
static int nm_owner(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	const char *name, *old, *now;
	if (sd_bus_message_read(m, "sss", &name, &old, &now) <= 0 || strcmp(name, NM))
		return 0;
	if (asking)
		drop(asking, "NetworkManager stopped");
	if (*now)
		do_register();
	return 0;
}

void agent_start(void)
{
	static int started;
	sd_bus *b = bus_system();
	if (started || !b)
		return;
	started = 1;
	if (sd_bus_add_object_vtable(b, NULL, AGENT_PATH, AGENT_IFACE, agent_vt, NULL) < 0)
		return;
	sd_bus_match_signal(b, NULL, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
	                    "NameOwnerChanged", nm_owner, NULL);
	do_register();
}
