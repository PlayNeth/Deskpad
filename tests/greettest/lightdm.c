/* LightDM's library, pretended, loaded before the real one (LD_PRELOAD): deskpad-greeter as it is, with no LightDM. What it's asked
 * goes to $FAKE_LOG, a line each. $FAKE_USERS: "login:Name:home" separated by commas. $FAKE_SLOW: ms before PAM asks for anything.
 * $FAKE_AUTO: ms until its timer logs its automatic user on. The password "right" is. Any line in $FAKE_LOG.do: the users have
 * changed. $FAKE_REFUSE: everybody turned down before anything's asked. $FAKE_TWICE: a code asked for along with the password, and
 * nothing done till both are answered. $FAKE_NOBODY: the timer runs out, but there's nobody to log on by itself. $FAKE_GUEST: there's a guest. $FAKE_BROKEN: only the session "other" starts. A user called
 * "free" needs no password. What's given up is said to be complete, as LightDM's own library does. Hibernating never works. */
#include <glib-object.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { char *login, *name, *home; } User;
static GObject *greeter, *list;
static GList *users;
static guint timer, automatic;
static int step, in_auth, answers;   /* (step: 1 the name is asked for, 2 the password) */

static void note(const char *what, const char *more)
{
	FILE *f = fopen(getenv("FAKE_LOG"), "a");
	if (f)
		fprintf(f, "%s%s%s\n", what, more ? " " : "", more ? more : ""), fclose(f);
}

static int number(const char *name) { const char *v = getenv(name); return v ? atoi(v) : 0; }

typedef GObject Fake;
typedef GObjectClass FakeClass;
G_DEFINE_TYPE(Fake, fake, G_TYPE_OBJECT)
static void fake_init(Fake *f) { (void)f; }
static void fake_class_init(FakeClass *c)
{
	GType t = G_TYPE_FROM_CLASS(c);
	g_signal_new("show-prompt", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 2, G_TYPE_STRING, G_TYPE_INT);
	g_signal_new("show-message", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 2, G_TYPE_STRING, G_TYPE_INT);
	g_signal_new("authentication-complete", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
	g_signal_new("autologin-timer-expired", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
	for (int i = 0; i < 3; i++)
		g_signal_new((const char *[]){"user-added", "user-changed", "user-removed"}[i], t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
		             G_TYPE_NONE, 1, G_TYPE_POINTER);
}

static int let_in;

static gboolean asks(gpointer a)
{
	(void)a;
	timer = 0;
	g_signal_emit_by_name(greeter, "show-prompt", step == 1 ? "login:" : "Password: ", step == 1 ? 0 : 1);
	if (step == 2 && number("FAKE_TWICE"))
		g_signal_emit_by_name(greeter, "show-prompt", "Code: ", 0);
	return FALSE;
}

static gboolean done(gpointer a)
{
	(void)a;
	timer = 0, in_auth = 0;
	g_signal_emit_by_name(greeter, "authentication-complete");
	return FALSE;
}

static void later(int ms, GSourceFunc f)
{
	if (timer)
		g_source_remove(timer);
	timer = f ? g_timeout_add((guint)ms, f, NULL) : 0;
}

static gboolean expired(gpointer a)
{
	(void)a;
	automatic = 0;
	g_signal_emit_by_name(greeter, "autologin-timer-expired");
	return FALSE;
}

static gboolean told(gpointer a)
{
	(void)a;
	char p[1024];
	snprintf(p, sizeof p, "%s.do", getenv("FAKE_LOG"));
	if (remove(p) == 0)
		g_signal_emit_by_name(list, "user-changed", users->data);
	return TRUE;
}

void *lightdm_greeter_new(void) { return greeter = g_object_new(fake_get_type(), NULL); }
gboolean lightdm_greeter_connect_to_daemon_sync(void *g, GError **e)
{
	(void)g, (void)e;
	if (number("FAKE_AUTO"))
		automatic = g_timeout_add((guint)number("FAKE_AUTO"), expired, NULL);
	g_timeout_add(50, told, NULL);
	return TRUE;
}
gboolean lightdm_greeter_get_is_authenticated(void *g) { (void)g; return let_in; }
gboolean lightdm_greeter_get_in_authentication(void *g) { (void)g; return in_auth; }
gboolean lightdm_greeter_cancel_authentication(void *g, GError **e) {
	(void)g, (void)e;
	if (in_auth)
		let_in = 0, later(20, done);
	return TRUE;
}
gboolean lightdm_greeter_authenticate(void *g, const char *who, GError **e)
{
	(void)g, (void)e;
	note("asks for", who ? who : "a name");
	step = who ? 2 : 1, in_auth = 1, let_in = who && !strcmp(who, "free"), answers = 0;
	later(number("FAKE_SLOW") + 1, let_in || number("FAKE_REFUSE") ? done : asks);
	return TRUE;
}
gboolean lightdm_greeter_authenticate_as_guest(void *g, GError **e)
{
	(void)g, (void)e;
	note("guest", NULL);
	in_auth = let_in = 1, later(50, done);
	return TRUE;
}
gboolean lightdm_greeter_authenticate_autologin(void *g, GError **e)
{
	(void)g, (void)e;
	note("automatic", NULL);
	if (number("FAKE_NOBODY"))
		return FALSE;
	let_in = 1, later(50, done);
	return TRUE;
}
void lightdm_greeter_cancel_autologin(void *g)
{
	(void)g;
	if (automatic)
		g_source_remove(automatic), automatic = 0;
}
gboolean lightdm_greeter_respond(void *g, const char *text, GError **e)
{
	(void)g, (void)e;
	char t[600];
	snprintf(t, sizeof t, "[%s]", text);
	note(step == 1 ? "name" : "password", t);
	if (step == 1)
		step = 2, later(1, asks);
	else {
		if (!answers++)
			let_in = !strcmp(text, "right");
		if (answers > number("FAKE_TWICE"))
			later(100 + number("FAKE_CHECK"), done);
	}
	return TRUE;
}
gboolean lightdm_greeter_start_session_sync(void *g, const char *key, GError **e)
{
	(void)g, (void)e;
	note("starts", key ? key : "the default");
	return !number("FAKE_BROKEN") || (key && !strcmp(key, "other"));
}
const char *lightdm_greeter_get_default_session_hint(void *g) { (void)g; return "deskpad"; }
const char *lightdm_greeter_get_select_user_hint(void *g) { (void)g; return NULL; }
gboolean lightdm_greeter_get_select_guest_hint(void *g) { (void)g; return FALSE; }
gboolean lightdm_greeter_get_has_guest_account_hint(void *g) { (void)g; return number("FAKE_GUEST"); }
gboolean lightdm_greeter_get_show_manual_login_hint(void *g) { (void)g; return number("FAKE_MANUAL"); }
gboolean lightdm_greeter_get_hide_users_hint(void *g) { (void)g; return FALSE; }

void *lightdm_user_list_get_instance(void)
{
	if (list)
		return list;
	list = g_object_new(fake_get_type(), NULL);
	char *all = strdup(getenv("FAKE_USERS"));
	for (char *u = strsep(&all, ","); u; u = strsep(&all, ",")) {
		User *n = calloc(1, sizeof *n);
		n->login = strsep(&u, ":"), n->name = strsep(&u, ":"), n->home = strsep(&u, ":");
		users = g_list_append(users, n);
	}
	return list;
}
GList *lightdm_user_list_get_users(void *l) { (void)l; return users; }
const char *lightdm_user_get_name(void *u) { return ((User *)u)->login; }
const char *lightdm_user_get_display_name(void *u) { return ((User *)u)->name; }
const char *lightdm_user_get_image(void *u) { (void)u; return NULL; }
const char *lightdm_user_get_home_directory(void *u) { return ((User *)u)->home; }
const char *lightdm_user_get_session(void *u) { (void)u; return NULL; }

static const char *const key[] = {"deskpad", "other"}, *const said[] = {"Deskpad", "Other"};
GList *lightdm_get_sessions(void)
{
	static GList *l;
	return l ? l : (l = g_list_append(g_list_append(NULL, (void *)&key[0]), (void *)&key[1]));
}
const char *lightdm_session_get_key(void *s) { return *(const char *const *)s; }
const char *lightdm_session_get_name(void *s) { return said[(const char *const *)s - key]; }
GList *lightdm_get_layouts(void) { return NULL; }
void *lightdm_get_layout(void) { return NULL; }
const char *lightdm_layout_get_name(void *l) { (void)l; return NULL; }
const char *lightdm_layout_get_description(void *l) { (void)l; return NULL; }
void lightdm_set_layout(void *l) { (void)l; }
gboolean lightdm_get_can_shutdown(void) { return TRUE; }
gboolean lightdm_get_can_restart(void) { return TRUE; }
gboolean lightdm_get_can_suspend(void) { return TRUE; }
gboolean lightdm_get_can_hibernate(void) { return TRUE; }
gboolean lightdm_shutdown(GError **e) { (void)e; note("shut down", NULL); return TRUE; }
gboolean lightdm_restart(GError **e) { (void)e; note("restart", NULL); return TRUE; }
gboolean lightdm_suspend(GError **e) { (void)e; note("suspend", NULL); return TRUE; }
gboolean lightdm_hibernate(GError **e)
{
	note("hibernate", NULL);
	g_set_error(e, g_quark_from_static_string("fake"), 1, "There isn't enough room to hibernate");
	return FALSE;
}
