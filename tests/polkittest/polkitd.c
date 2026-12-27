/* polkitd: a pretend polkit on the system bus, told what to do a line at a time, and saying what comes of it:
 *   ask COOKIE MESSAGE   the agent that registered asked to let someone through: "COOKIE ok", or "COOKIE" and the error's name
 *   stop COOKIE          the agent told that's off
 *   leave / come         the name given up, and taken again (polkit restarted)
 *   stranger             asked by a program that isn't polkit: "stranger" and the error's name
 * "registered" is said each time an agent does. */
#include <poll.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <systemd/sd-bus.h>
#include <unistd.h>

#define NAME "org.freedesktop.PolicyKit1"
#define AGENT NAME ".AuthenticationAgent"
static char agent[64], path[128];

static int reg(sd_bus_message *m, void *u, sd_bus_error *e)
{
	(void)u, (void)e;
	const char *lang, *p;
	sd_bus_message_skip(m, "(sa{sv})");
	if (sd_bus_message_read(m, "ss", &lang, &p) < 0)
		return -1;
	snprintf(agent, sizeof agent, "%s", sd_bus_message_get_sender(m)), snprintf(path, sizeof path, "%s", p);
	puts("registered");
	return sd_bus_reply_method_return(m, "");
}

static const sd_bus_vtable vt[] = {
    SD_BUS_VTABLE_START(SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RegisterAuthenticationAgent", "(sa{sv})ss", "", reg, 0),
    SD_BUS_VTABLE_END
};

static int answered(sd_bus_message *m, void *u, sd_bus_error *e)
{
	(void)e;
	const sd_bus_error *x = sd_bus_message_get_error(m);
	printf("%s %s\n", (char *)u, x ? x->name : "ok");
	return 0;
}

static int ask(sd_bus *b, const char *cookie, const char *message)
{
	return sd_bus_call_method_async(b, NULL, agent, path, AGENT, "BeginAuthentication", answered, strdup(cookie), "sssa{ss}sa(sa{sv})",
	                                "org.example.act", message, "", 1, "program", "/bin/true", cookie, 1, "unix-user", 1, "uid", "u",
	                                (uint32_t)getuid());
}

int main(void)
{
	sd_bus *b, *other;
	char line[300], a[100], c[200];
	setvbuf(stdout, NULL, _IOLBF, 0), setvbuf(stdin, NULL, _IONBF, 0);   /* (a line read is a line poll() knows of) */
	if (sd_bus_open_system(&b) < 0 || sd_bus_open_system(&other) < 0 ||
	    sd_bus_add_object_vtable(b, NULL, "/org/freedesktop/PolicyKit1/Authority", NAME ".Authority", vt, NULL) < 0 ||
	    sd_bus_request_name(b, NAME, 0) < 0)
		return 1;
	puts("here");
	for (;;) {
		while (sd_bus_process(b, NULL) > 0 || sd_bus_process(other, NULL) > 0)
			;
		sd_bus_flush(b), sd_bus_flush(other);
		struct pollfd p[3] = {{0, POLLIN, 0}, {sd_bus_get_fd(b), POLLIN, 0}, {sd_bus_get_fd(other), POLLIN, 0}};
		poll(p, 3, 1000);
		if (!p[0].revents)
			continue;
		if (!fgets(line, sizeof line, stdin))
			return 0;
		if (sscanf(line, "ask %99s %199[^\n]", a, c) == 2)
			ask(b, a, c);
		else if (sscanf(line, "stop %99s", a) == 1)
			sd_bus_call_method_async(b, NULL, agent, path, AGENT, "CancelAuthentication", NULL, NULL, "s", a);
		else if (!strncmp(line, "leave", 5))
			sd_bus_release_name(b, NAME);
		else if (!strncmp(line, "come", 4))
			sd_bus_request_name(b, NAME, 0);
		else if (!strncmp(line, "stranger", 8))
			ask(other, "stranger", "From somebody else");
	}
}
