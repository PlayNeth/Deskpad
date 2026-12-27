/* deskpad-greeter's login: LightDM through liblightdm-gobject, or the test mode's pretend one (greeter.h says
 * what each call does). liblightdm is GLib's: its replies come through GLib's main loop, which runs inside the
 * toolkit's (glib_poll below: the toolkit waits on GLib's descriptors with its own, and GLib's due callbacks are
 * run before it goes on). */
#define _GNU_SOURCE
#include "greeter.h"
#include "config.h"
#include "ui.h"

#include <lightdm.h>
#include <X11/Xatom.h>
#include <dirent.h>
#include <poll.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int test;
static LightDMGreeter *greeter;

/* ---- GLib's loop inside the toolkit's ---- */

static GPollFD *gfds;
static int gcap;
static struct pollfd *all;
static int all_cap;

static int glib_poll(struct pollfd *fds, int n, int timeout)
{
	GMainContext *ctx = g_main_context_default();
	if (!g_main_context_acquire(ctx))   /* (another thread runs it: only ours, then) */
		return poll(fds, (nfds_t)n, timeout);
	gint prio = 0, gtimeout = -1;
	g_main_context_prepare(ctx, &prio);
	int ng;
	while ((ng = g_main_context_query(ctx, prio, &gtimeout, gfds, gcap)) > gcap) {
		GPollFD *more = realloc(gfds, (size_t)ng * sizeof *more);
		if (!more) {
			ng = gcap;
			break;
		}
		gfds = more, gcap = ng;
	}
	if (n + ng > all_cap) {
		struct pollfd *more = realloc(all, (size_t)(n + ng) * sizeof *more);
		if (!more) {   /* (no room for GLib's: the toolkit's alone, GLib looked at next time round) */
			g_main_context_release(ctx);
			return poll(fds, (nfds_t)n, timeout);
		}
		all = more, all_cap = n + ng;
	}
	memcpy(all, fds, (size_t)n * sizeof *all);
	for (int i = 0; i < ng; i++)
		all[n + i] = (struct pollfd){gfds[i].fd, (short)gfds[i].events, 0};
	int t = timeout < 0 ? gtimeout : gtimeout < 0 || timeout < gtimeout ? timeout : gtimeout;
	int r = poll(all, (nfds_t)(n + ng), t), ours = 0;
	for (int i = 0; i < n; i++) {
		fds[i].revents = r > 0 ? all[i].revents : 0;
		ours += fds[i].revents != 0;
	}
	for (int i = 0; i < ng; i++)
		gfds[i].revents = r > 0 ? (gushort)all[n + i].revents : 0;
	if (g_main_context_check(ctx, prio, gfds, ng))
		g_main_context_dispatch(ctx);
	g_main_context_release(ctx);
	return r < 0 ? r : ours;
}

/* ---- the pretend login (test mode) ---- */

static guint fake_source;
static int fake_step;              /* 0 nothing asked, 1 the user's name asked for, 2 the password */
static char fake_user[256];

static void fake_stop(void)
{
	if (fake_source)
		g_source_remove(fake_source);
	fake_source = 0;
}

static gboolean fake_ask(gpointer arg)
{
	(void)arg;
	fake_source = 0;
	if (fake_step == 1)
		on_prompt("login:", 0);
	else
		on_prompt("Password: ", 1);
	return G_SOURCE_REMOVE;
}

static gboolean fake_done(gpointer arg)
{
	fake_source = 0;
	fake_step = 0;
	on_complete(GPOINTER_TO_INT(arg));
	return G_SOURCE_REMOVE;
}

/* ---- LightDM's signals ---- */

static void sig_prompt(LightDMGreeter *g, const gchar *text, LightDMPromptType type, gpointer data)
{
	(void)g, (void)data;
	on_prompt(text ? text : "", type == LIGHTDM_PROMPT_TYPE_SECRET);
}

static void sig_message(LightDMGreeter *g, const gchar *text, LightDMMessageType type, gpointer data)
{
	(void)g, (void)data;
	on_message(text ? text : "", type == LIGHTDM_MESSAGE_TYPE_ERROR);
}

static void sig_complete(LightDMGreeter *g, gpointer data)
{
	(void)data;
	on_complete(lightdm_greeter_get_is_authenticated(g));
}

static void sig_autologin(LightDMGreeter *g, gpointer data)
{
	(void)g, (void)data;
	on_autologin();
}

static void sig_users(LightDMUserList *list, LightDMUser *user, gpointer data)
{
	(void)list, (void)user, (void)data;
	on_users_changed();
}

int be_init(int t)
{
	test = t;
	ui_poll_hook(glib_poll);
	if (test)
		return 0;
	greeter = lightdm_greeter_new();
	g_signal_connect(greeter, LIGHTDM_GREETER_SIGNAL_SHOW_PROMPT, G_CALLBACK(sig_prompt), NULL);
	g_signal_connect(greeter, LIGHTDM_GREETER_SIGNAL_SHOW_MESSAGE, G_CALLBACK(sig_message), NULL);
	g_signal_connect(greeter, LIGHTDM_GREETER_SIGNAL_AUTHENTICATION_COMPLETE, G_CALLBACK(sig_complete), NULL);
	g_signal_connect(greeter, LIGHTDM_GREETER_SIGNAL_AUTOLOGIN_TIMER_EXPIRED, G_CALLBACK(sig_autologin), NULL);
	GError *err = NULL;
	if (!lightdm_greeter_connect_to_daemon_sync(greeter, &err)) {
		fprintf(stderr, "deskpad-greeter: can't connect to LightDM: %s\n", err ? err->message : "?");
		g_clear_error(&err);
		return -1;
	}
	return 0;
}

/* ---- users ---- */

/* (as LightDM lists them by default: minimum-uid 1000, hidden-shells, no system accounts) */
static int listable(const struct passwd *pw)
{
	if (pw->pw_uid < 1000 || pw->pw_uid >= 60000 || !pw->pw_shell)
		return 0;
	const char *sh = strrchr(pw->pw_shell, '/');
	sh = sh ? sh + 1 : pw->pw_shell;
	return strcmp(sh, "nologin") && strcmp(sh, "false");
}

static int fake_users(GUser **out)
{
	/* (DESKPAD_GREETER_PASSWD: a file in /etc/passwd's form to take them from instead, for screenshots) */
	const char *file = getenv("DESKPAD_GREETER_PASSWD");
	FILE *f = file && *file ? fopen(file, "r") : NULL;
	if (!f)
		setpwent();
	GUser *u = NULL;
	int n = 0, cap = 0;
	for (struct passwd *pw; (pw = f ? fgetpwent(f) : getpwent());) {
		if (!listable(pw))
			continue;
		if (n == cap) {
			GUser *more = realloc(u, (size_t)(cap = cap ? cap * 2 : 16) * sizeof *more);
			if (!more)
				break;
			u = more;
		}
		GUser *g = &u[n++];
		memset(g, 0, sizeof *g);
		snprintf(g->name, sizeof g->name, "%s", pw->pw_name);
		int real = pw->pw_gecos ? (int)strcspn(pw->pw_gecos, ",") : 0;
		snprintf(g->title, sizeof g->title, "%.*s", real ? real : (int)sizeof g->title,
		         real ? pw->pw_gecos : pw->pw_name);
		snprintf(g->home, sizeof g->home, "%s", pw->pw_dir ? pw->pw_dir : "");
	}
	if (f)
		fclose(f);
	else
		endpwent();
	*out = u;
	return n;
}

int be_users(GUser **out)
{
	if (test)
		return fake_users(out);
	static int heard;
	LightDMUserList *list = lightdm_user_list_get_instance();
	if (!heard) {   /* (accounts added, gone, or changed: their pictures, their names) */
		g_signal_connect(list, LIGHTDM_USER_LIST_SIGNAL_USER_ADDED, G_CALLBACK(sig_users), NULL);
		g_signal_connect(list, LIGHTDM_USER_LIST_SIGNAL_USER_CHANGED, G_CALLBACK(sig_users), NULL);
		g_signal_connect(list, LIGHTDM_USER_LIST_SIGNAL_USER_REMOVED, G_CALLBACK(sig_users), NULL);
		heard = 1;
	}
	GList *users = lightdm_user_list_get_users(list);
	int n = 0, len = (int)g_list_length(users);
	GUser *u = calloc((size_t)(len ? len : 1), sizeof *u);
	if (!u) {
		*out = NULL;
		return 0;
	}
	for (GList *l = users; l; l = l->next) {
		LightDMUser *lu = l->data;
		const char *name = lightdm_user_get_name(lu), *disp = lightdm_user_get_display_name(lu),
		           *img = lightdm_user_get_image(lu), *home = lightdm_user_get_home_directory(lu),
		           *sess = lightdm_user_get_session(lu);
		if (!name)
			continue;
		GUser *g = &u[n++];
		snprintf(g->name, sizeof g->name, "%s", name);
		snprintf(g->title, sizeof g->title, "%s", disp && *disp ? disp : name);
		snprintf(g->face, sizeof g->face, "%s", img ? img : "");
		snprintf(g->home, sizeof g->home, "%s", home ? home : "");
		snprintf(g->session, sizeof g->session, "%s", sess ? sess : "");
	}
	*out = u;
	return n;
}

/* ---- sessions ---- */

static int by_name(const void *a, const void *b)
{
	return strcmp(((const GSession *)a)->name, ((const GSession *)b)->name);
}

/* (test mode: the X sessions installed, as LightDM finds them: xsessions/ in $XDG_DATA_DIRS) */
static int fake_sessions(GSession **out)
{
	const char *dirs = getenv("XDG_DATA_DIRS");
	char buf[2048];
	snprintf(buf, sizeof buf, "%s", dirs && *dirs ? dirs : "/usr/local/share:/usr/share");
	GSession *s = NULL;
	int n = 0;
	for (char *save = NULL, *d = strtok_r(buf, ":", &save); d; d = strtok_r(NULL, ":", &save)) {
		char path[1200];
		snprintf(path, sizeof path, "%s/xsessions", d);
		DIR *dir = opendir(path);
		if (!dir)
			continue;
		for (struct dirent *e; (e = readdir(dir));) {
			size_t len = strlen(e->d_name);
			if (len < 9 || strcmp(e->d_name + len - 8, ".desktop"))
				continue;
			char key[128], file[1500];
			snprintf(key, sizeof key, "%.*s", (int)(len - 8), e->d_name);
			int dup = 0;
			for (int i = 0; i < n; i++)
				dup |= !strcmp(s[i].key, key);
			snprintf(file, sizeof file, "%s/%s", path, e->d_name);
			Config *c = dup ? NULL : config_load(file);
			if (!c)
				continue;
			const char *name = config_get(c, "Desktop Entry", "Name", "");
			if (*name && !config_bool(c, "Desktop Entry", "NoDisplay", 0) && !config_bool(c, "Desktop Entry", "Hidden", 0)) {
				GSession *more = realloc(s, (size_t)(n + 1) * sizeof *more);
				if (more) {
					s = more;
					snprintf(s[n].key, sizeof s[n].key, "%s", key);
					snprintf(s[n].name, sizeof s[n].name, "%s", name);
					n++;
				}
			}
			config_free(c);
		}
		closedir(dir);
	}
	if (n)   /* (by name, as LightDM has them) */
		qsort(s, (size_t)n, sizeof *s, by_name);
	*out = s;
	return n;
}

int be_sessions(GSession **out)
{
	if (test)
		return fake_sessions(out);
	GList *list = lightdm_get_sessions();
	int len = (int)g_list_length(list), n = 0;
	GSession *s = calloc((size_t)(len ? len : 1), sizeof *s);
	if (!s) {
		*out = NULL;
		return 0;
	}
	for (GList *l = list; l; l = l->next) {
		const char *key = lightdm_session_get_key(l->data), *name = lightdm_session_get_name(l->data);
		if (!key)
			continue;
		snprintf(s[n].key, sizeof s[n].key, "%s", key);
		snprintf(s[n].name, sizeof s[n].name, "%s", name && *name ? name : key);
		n++;
	}
	*out = s;
	return n;
}

/* ---- keyboard layouts ---- */

static LightDMLayout *kb[16];   /* (LightDM's, for each offered) */

/* (test mode: a layout's name for people, from XKB's own list) */
static void xkb_desc(const char *name, char *out, size_t n)
{
	snprintf(out, n, "%s", name);
	FILE *f = fopen("/usr/share/X11/xkb/rules/evdev.lst", "r");
	if (!f)
		return;
	char line[512];
	int in = 0;
	size_t len = strlen(name);
	while (fgets(line, sizeof line, f)) {
		if (line[0] == '!') {
			in = !strncmp(line, "! layout", 8);
			continue;
		}
		char *p = line;
		while (*p == ' ')
			p++;
		if (in && !strncmp(p, name, len) && p[len] == ' ') {
			p += len;
			while (*p == ' ')
				p++;
			p[strcspn(p, "\n")] = 0;
			snprintf(out, n, "%s", p);
			break;
		}
	}
	fclose(f);
}

/* (test mode: the layouts the X server has, from the root's _XKB_RULES_NAMES: rules, model, layouts...) */
static void xkb_current(Display *dpy, char *out, size_t n)
{
	snprintf(out, n, "us");
	Atom a = XInternAtom(dpy, "_XKB_RULES_NAMES", False), type;
	int fmt;
	unsigned long items, after;
	unsigned char *data = NULL;
	if (XGetWindowProperty(dpy, DefaultRootWindow(dpy), a, 0, 1024, False, XA_STRING, &type, &fmt, &items, &after,
	                       &data) == Success && data && fmt == 8) {
		const char *p = (const char *)data, *end = p + items;
		for (int field = 0; p < end && field < 2; field++)
			p += strnlen(p, (size_t)(end - p)) + 1;
		if (p < end && *p)
			snprintf(out, n, "%.*s", (int)strnlen(p, (size_t)(end - p)), p);
	}
	if (data)
		XFree(data);
}

int be_layouts(Display *dpy, const char *wanted, GLayout **out, int *cur)
{
	char names[512], now[128] = "us";
	LightDMLayout *current = NULL;
	GList *known = NULL;
	if (test)
		xkb_current(dpy, now, sizeof now);
	else {
		known = lightdm_get_layouts();
		current = lightdm_get_layout();
		if (current && lightdm_layout_get_name(current))
			snprintf(now, sizeof now, "%s", lightdm_layout_get_name(current));
	}
	now[strcspn(now, ",")] = 0;   /* (the first of several: the one in use) */
	if (wanted && *wanted)
		snprintf(names, sizeof names, "%s", wanted);
	else
		snprintf(names, sizeof names, "%s,us", now);
	GLayout *l = calloc(16, sizeof *l);
	int n = 0;
	*cur = -1;
	for (char *save = NULL, *t = strtok_r(names, ", ", &save); t && l && n < 16; t = strtok_r(NULL, ", ", &save)) {
		int dup = 0;
		for (int i = 0; i < n; i++)
			dup |= !strcmp(l[i].name, t);
		if (dup)
			continue;
		if (test)
			xkb_desc(t, l[n].desc, sizeof l[n].desc);
		else {
			LightDMLayout *found = NULL;
			for (GList *k = known; k && !found; k = k->next)
				if (lightdm_layout_get_name(k->data) && !strcmp(lightdm_layout_get_name(k->data), t))
					found = k->data;
			if (!found)
				continue;   /* (not a layout XKB knows) */
			const char *d = lightdm_layout_get_description(found);
			snprintf(l[n].desc, sizeof l[n].desc, "%s", d && *d ? d : t);
			kb[n] = found;
		}
		snprintf(l[n].name, sizeof l[n].name, "%s", t);
		if (!strcmp(t, now))
			*cur = n;
		n++;
	}
	*out = l;
	return l ? n : 0;
}

void be_set_layout(int i)
{
	if (test)
		printf("deskpad-greeter: test mode: keyboard layout %d chosen\n", i);
	else if (i >= 0 && i < 16 && kb[i])
		lightdm_set_layout(kb[i]);
}

/* ---- hints ---- */

const char *be_default_session(void)
{
	return test ? NULL : lightdm_greeter_get_default_session_hint(greeter);
}

const char *be_select_user(void)
{
	return test ? NULL : lightdm_greeter_get_select_user_hint(greeter);
}

int be_select_guest(void)
{
	return test ? 0 : lightdm_greeter_get_select_guest_hint(greeter);
}

int be_has_guest(void)
{
	return test ? 1 : lightdm_greeter_get_has_guest_account_hint(greeter);
}

int be_manual_login(void)
{
	return test ? getenv("DESKPAD_GREETER_MANUAL") != NULL : lightdm_greeter_get_show_manual_login_hint(greeter);
}

int be_hide_users(void)
{
	return test ? 0 : lightdm_greeter_get_hide_users_hint(greeter);
}

/* ---- logging on ---- */

void be_authenticate(const char *name, int guest)
{
	if (test) {
		fake_stop();
		snprintf(fake_user, sizeof fake_user, "%s", name ? name : "");
		if (guest) {
			fake_step = 0;
			fake_source = g_timeout_add(300, fake_done, GINT_TO_POINTER(1));
		} else {
			fake_step = name ? 2 : 1;
			fake_source = g_idle_add(fake_ask, NULL);
		}
		return;
	}
	GError *err = NULL;
	if (lightdm_greeter_get_in_authentication(greeter))
		lightdm_greeter_cancel_authentication(greeter, NULL);
	int ok = guest ? lightdm_greeter_authenticate_as_guest(greeter, &err) : lightdm_greeter_authenticate(greeter, name, &err);
	if (!ok) {
		on_message(err ? err->message : "?", 1);
		g_clear_error(&err);
	}
}

void be_respond(const char *text)
{
	if (test) {
		if (fake_step == 1) {   /* (the name: now the password) */
			snprintf(fake_user, sizeof fake_user, "%s", text);
			fake_step = 2;
			fake_source = g_idle_add(fake_ask, NULL);
		} else if (fake_step == 2) {
			fake_stop();
			fake_source = g_timeout_add(600, fake_done, GINT_TO_POINTER(!strcmp(text, "test")));
		}
		return;
	}
	GError *err = NULL;
	if (!lightdm_greeter_respond(greeter, text, &err)) {
		on_message(err ? err->message : "?", 1);
		g_clear_error(&err);
	}
}

void be_cancel(void)
{
	if (test) {
		fake_stop();
		fake_step = 0;
	} else if (lightdm_greeter_get_in_authentication(greeter))
		lightdm_greeter_cancel_authentication(greeter, NULL);
}

int be_autologin(void)
{
	return !test && lightdm_greeter_authenticate_autologin(greeter, NULL) ? 0 : -1;
}

void be_cancel_autologin(void)
{
	if (!test)
		lightdm_greeter_cancel_autologin(greeter);
}

int be_start_session(const char *key, char *err, size_t n)
{
	if (test) {
		printf("deskpad-greeter: test mode: %s logged on, session %s\n", *fake_user ? fake_user : "the guest",
		       key && *key ? key : "(default)");
		fflush(stdout);
		return 0;
	}
	GError *e = NULL;
	if (lightdm_greeter_start_session_sync(greeter, key && *key ? key : NULL, &e))
		return 0;
	snprintf(err, n, "%s", e ? e->message : "");
	g_clear_error(&e);
	return -1;
}

/* ---- the power buttons ---- */

int be_can(int what)
{
	if (test)
		return 1;
	switch (what) {
	case POWER_SHUTDOWN: return lightdm_get_can_shutdown();
	case POWER_RESTART: return lightdm_get_can_restart();
	case POWER_SUSPEND: return lightdm_get_can_suspend();
	default: return lightdm_get_can_hibernate();
	}
}

int be_power(int what, char *err, size_t n)
{
	static const char *const said[] = {"shut down", "restart", "suspend", "hibernate"};
	if (test) {
		printf("deskpad-greeter: test mode: would %s now\n", said[what & 3]);
		fflush(stdout);
		return 0;
	}
	GError *e = NULL;
	int ok = what == POWER_SHUTDOWN ? lightdm_shutdown(&e) : what == POWER_RESTART ? lightdm_restart(&e)
	       : what == POWER_SUSPEND ? lightdm_suspend(&e) : lightdm_hibernate(&e);
	if (!ok)
		snprintf(err, n, "%s", e ? e->message : "");
	g_clear_error(&e);
	return ok ? 0 : -1;
}
