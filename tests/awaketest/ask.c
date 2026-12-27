/* ask: a program on the session bus that does what it's told, a line at a time, and answers each with one:
 *   inhibit PATH NAME       org.freedesktop.ScreenSaver.Inhibit: its cookie (0: it failed)
 *   uninhibit PATH COOKIE   1 when it worked
 *   get METHOD              one of its methods with an answer (GetActive, GetSessionIdleTime): the number (-1: it failed)
 *   do METHOD               one with none: 1 when it worked
 *   portal HANDLE NAME FLAGS / close HANDLE   the portal's Inhibit, as xdg-desktop-portal asks its backend, and its end
 * ask listen: what org.freedesktop.ScreenSaver's ActiveChanged says, a line each: "PATH 1" or "PATH 0" (as KeePassXC hears
 *   it: from whoever has the name)
 * ask login: a logind on the system bus, whose list of inhibitors is told on its input: "hold WHAT WHO MODE", "none" */
#include "sdbus.h"

#include <poll.h>
#include <stdio.h>
#include <string.h>

#define SAVER "org.freedesktop.ScreenSaver"

static char what[64], who[64], mode[16];

static int list(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	sd_bus_message *r = NULL;
	sd_bus_message_new_method_return(m, &r);
	sd_bus_message_open_container(r, 'a', "(ssssuu)");
	sd_bus_message_append(r, "(ssssuu)", "sleep", "NetworkManager", "a delay, not a block", "delay", 0, 1);
	if (*what)
		sd_bus_message_append(r, "(ssssuu)", what, who, "", mode, 0, 1);
	sd_bus_message_close_container(r);
	int k = sd_bus_send(NULL, r, NULL);
	sd_bus_message_unref(r);
	return k;
}

static int blocked(sd_bus *b, const char *p, const char *i, const char *n, sd_bus_message *r, void *u, sd_bus_error *e)
{
	(void)b, (void)p, (void)i, (void)n, (void)u, (void)e;
	return sd_bus_message_append(r, "s", what);
}

static const sd_bus_vtable login[] = {
    SD_BUS_VTABLE_START(SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("ListInhibitors", "", "a(ssssuu)", list, 0),
    SD_BUS_PROPERTY("BlockInhibited", "s", blocked, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
    SD_BUS_VTABLE_END
};

static int be_login(void)
{
	sd_bus *b;
	char line[200];
	if (sd_bus_open_system(&b) < 0 ||
	    sd_bus_add_object_vtable(b, NULL, "/org/freedesktop/login1", "org.freedesktop.login1.Manager", login, NULL) < 0 ||
	    sd_bus_request_name(b, "org.freedesktop.login1", 0) < 0)
		return 1;
	puts("1");
	for (;;) {
		while (sd_bus_process(b, NULL) > 0)
			;
		struct pollfd p[2] = {{0, POLLIN, 0}, {sd_bus_get_fd(b), POLLIN, 0}};
		poll(p, 2, 1000);
		if (!p[0].revents)
			continue;
		if (!fgets(line, sizeof line, stdin))
			return 0;
		if (sscanf(line, "hold %63s %63s %15s", what, who, mode) != 3)
			*what = 0;
		sd_bus_emit_properties_changed(b, "/org/freedesktop/login1", "org.freedesktop.login1.Manager", "BlockInhibited", NULL);
		puts("1");
	}
}

static int told(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	int up = -1;
	sd_bus_message_read(m, "b", &up);
	printf("%s %d\n", sd_bus_message_get_path(m), up);
	return 0;
}

static int listen_on(void)
{
	sd_bus *b;
	if (sd_bus_open_user(&b) < 0 || sd_bus_match_signal(b, NULL, SAVER, NULL, SAVER, "ActiveChanged", told, NULL) < 0)
		return 1;
	puts("1");
	while (sd_bus_process(b, NULL) >= 0)
		sd_bus_wait(b, (uint64_t)-1);
	return 0;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (argc > 1 && !strcmp(argv[1], "login"))
		return be_login();
	if (argc > 1 && !strcmp(argv[1], "listen"))
		return listen_on();
	sd_bus *b;
	char line[300], a[100], s[100];
	unsigned n;
	if (sd_bus_open_user(&b) < 0)
		return 1;
	puts("1");
	while (fgets(line, sizeof line, stdin)) {
		sd_bus_message *r = NULL;
		if (sscanf(line, "inhibit %99s %99[^\n]", a, s) == 2) {
			uint32_t c = 0;
			if (sd_bus_call_method(b, SAVER, a, SAVER, "Inhibit", NULL, &r, "ss", s, "a test") >= 0)
				sd_bus_message_read(r, "u", &c);
			printf("%u\n", c);
		} else if (sscanf(line, "uninhibit %99s %u", a, &n) == 2)
			printf("%d\n", sd_bus_call_method(b, SAVER, a, SAVER, "UnInhibit", NULL, NULL, "u", n) >= 0);
		else if (sscanf(line, "get %99s", a) == 1) {
			int v = -1;
			if (sd_bus_call_method(b, SAVER, "/ScreenSaver", SAVER, a, NULL, &r, "") >= 0 && sd_bus_message_read(r, "u", &v) < 0)
				sd_bus_message_read(r, "b", &v);
			printf("%d\n", v);
		} else if (sscanf(line, "do %99s", a) == 1)
			printf("%d\n", sd_bus_call_method(b, SAVER, "/ScreenSaver", SAVER, a, NULL, NULL, "") >= 0);
		else if (sscanf(line, "portal %99s %99s %u", a, s, &n) == 3)
			printf("%d\n", sd_bus_call_method(b, "org.freedesktop.impl.portal.desktop.deskpad", "/org/freedesktop/portal/desktop",
			       "org.freedesktop.impl.portal.Inhibit", "Inhibit", NULL, NULL, "ossua{sv}", a, s, "", n, 1, "reason", "s", "because") >= 0);
		else if (sscanf(line, "close %99s", a) == 1)
			printf("%d\n", sd_bus_call_method(b, "org.freedesktop.impl.portal.desktop.deskpad", a, "org.freedesktop.impl.portal.Request",
			       "Close", NULL, NULL, "") >= 0);
		else
			puts("what?");
		sd_bus_message_unref(r);
	}
	return 0;
}
