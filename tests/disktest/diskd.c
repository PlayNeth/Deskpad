/* diskd DISKD.PY FOLDER: a pretend UDisks2 on the system bus that $DBUS_SYSTEM_BUS_ADDRESS names, for Disk Management. Its
 * disks are files in the folder; what's asked of them is done by diskd.py with the real tools (sfdisk, mke2fs, resize2fs...),
 * and what there is is read from the "state" file that leaves: "obj PATH", then "if INTERFACE", then "p NAME SIGNATURE VALUE".
 * After a partition table is written the partitions are gone for a moment ("gap MS" in its answer), as the kernel has it. */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <systemd/sd-bus.h>
#include <time.h>
#include <unistd.h>

#define UD "org.freedesktop.UDisks2"

static sd_bus *bus;
static const char *script, *folder;
static double gap_till;

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

/* the state file's objects, each handed to f; those with a Partition aren't there during a gap, but for the system's
   own: nothing's written to that disk, and the kernel doesn't let go of what's mounted */
typedef struct { char path[200], text[6000]; int part; } Obj;
static int objects(int (*f)(const Obj *, void *), void *arg)
{
	char p[600], l[1000];
	snprintf(p, sizeof p, "%s/state", folder);
	FILE *in = fopen(p, "r");
	Obj o = {0};
	int n = 0, more = in != NULL;
	while (more) {
		more = fgets(l, sizeof l, in) != NULL;
		if (!more || !strncmp(l, "obj ", 4)) {
			if (*o.path && !(o.part && now() < gap_till) && f(&o, arg))
				n++;
			memset(&o, 0, sizeof o);
			if (more)
				snprintf(o.path, sizeof o.path, "%.*s", (int)strcspn(l + 4, "\n"), l + 4);
			continue;
		}
		if (!strcmp(l, "if " UD ".Partition\n"))
			o.part = !strstr(o.path, "/pretend9");
		strncat(o.text, l, sizeof o.text - strlen(o.text) - 1);
	}
	if (in)
		fclose(in);
	return n;
}

static int is_path(const Obj *o, void *path)
{
	return !strcmp(o->path, path);
}

/* an object's lines as a{sa{sv}} */
static void interfaces(sd_bus_message *r, char *text)
{
	int open = 0;
	sd_bus_message_open_container(r, 'a', "{sa{sv}}");
	for (char *l = strtok(text, "\n"); l; l = strtok(NULL, "\n")) {
		if (!strncmp(l, "if ", 3)) {
			if (open)
				sd_bus_message_close_container(r), sd_bus_message_close_container(r);
			sd_bus_message_open_container(r, 'e', "sa{sv}");
			sd_bus_message_append(r, "s", l + 3);
			sd_bus_message_open_container(r, 'a', "{sv}");
			open = 1;
			continue;
		}
		char *name = l + 2, *sig = strchr(name, ' '), *v = sig ? strchr(sig + 1, ' ') : NULL;
		if (!v)
			continue;
		*sig++ = 0, *v++ = 0;
		if (!strcmp(sig, "t"))
			sd_bus_message_append(r, "{sv}", name, sig, (uint64_t)strtoull(v, NULL, 10));
		else if (!strcmp(sig, "u"))
			sd_bus_message_append(r, "{sv}", name, sig, (uint32_t)atoi(v));
		else if (!strcmp(sig, "b"))
			sd_bus_message_append(r, "{sv}", name, sig, atoi(v));
		else if (!strcmp(sig, "ay") || !strcmp(sig, "aay")) {
			sd_bus_message_open_container(r, 'e', "sv");
			sd_bus_message_append(r, "s", name);
			sd_bus_message_open_container(r, 'v', sig);
			if (sig[1] == 'a')
				sd_bus_message_open_container(r, 'a', "ay");
			if (sig[1] != 'a' || *v)
				sd_bus_message_append_array(r, 'y', v, strlen(v) + 1);
			if (sig[1] == 'a')
				sd_bus_message_close_container(r);
			sd_bus_message_close_container(r), sd_bus_message_close_container(r);
		} else
			sd_bus_message_append(r, "{sv}", name, sig, v);
	}
	if (open)
		sd_bus_message_close_container(r), sd_bus_message_close_container(r);
	sd_bus_message_close_container(r);
}

static int managed(const Obj *o, void *r)
{
	Obj c = *o;
	sd_bus_message_open_container(r, 'e', "oa{sa{sv}}");
	sd_bus_message_append(r, "o", c.path);
	interfaces(r, c.text);
	sd_bus_message_close_container(r);
	return 1;
}

static void changed(void)
{
	/* (Deskpad reads everything again for any of its signals) */
	sd_bus_message *s = NULL;
	if (sd_bus_message_new_signal(bus, &s, "/org/freedesktop/UDisks2", "org.freedesktop.DBus.ObjectManager", "InterfacesRemoved") < 0)
		return;
	sd_bus_message_append(s, "oas", "/org/freedesktop/UDisks2/block_devices/none", 0);
	sd_bus_send(bus, s, NULL);
	sd_bus_message_unref(s);
}

static int on_call(sd_bus_message *m, void *u, sd_bus_error *e)
{
	(void)u, (void)e;
	uint8_t type = 0;
	sd_bus_message_get_type(m, &type);
	const char *path = sd_bus_message_get_path(m), *iface = sd_bus_message_get_interface(m), *member = sd_bus_message_get_member(m);
	if (type != SD_BUS_MESSAGE_METHOD_CALL || !path || !iface || !member)
		return 0;
	sd_bus_message *r = NULL;
	if (!strcmp(member, "GetManagedObjects")) {
		sd_bus_message_new_method_return(m, &r);
		sd_bus_message_open_container(r, 'a', "{oa{sa{sv}}}");
		objects(managed, r);
		sd_bus_message_close_container(r);
		sd_bus_send(bus, r, NULL);
		sd_bus_message_unref(r);
		return 1;
	}
	if (strncmp(iface, UD, sizeof UD - 1))
		return 0;
	if (!strstr(path, "/Manager") && !objects(is_path, (void *)path)) {
		char t[300];
		snprintf(t, sizeof t, "Object does not exist at path “%s”", path);
		return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_UNKNOWN_METHOD, "%s", t) < 0 ? -1 : 1;
	}
	/* its arguments as words: text and numbers as they are, options as KEY=VALUE */
	char *av[40] = {"python3", (char *)script, (char *)folder, strdup(path), NULL}, w[700];
	int n = 5;
	snprintf(w, sizeof w, "%s.%s", iface + sizeof UD, member), av[4] = strdup(w);
	char t;
	const char *c;
	while (n < 38 && sd_bus_message_peek_type(m, &t, &c) > 0) {
		const char *s = "";
		uint64_t x = 0;
		if (t == 's')
			sd_bus_message_read(m, "s", &s), av[n++] = strdup(s);
		else if (t == 't')
			sd_bus_message_read(m, "t", &x), snprintf(w, sizeof w, "%llu", (unsigned long long)x), av[n++] = strdup(w);
		else if (t == 'a') {
			sd_bus_message_enter_container(m, 'a', "{sv}");
			while (n < 38 && sd_bus_message_enter_container(m, 'e', "sv") > 0) {
				const char *k = "", *vs = "";
				int b = 0;
				sd_bus_message_read(m, "s", &k);
				sd_bus_message_peek_type(m, NULL, &c);
				if (*c == 'b')
					sd_bus_message_read(m, "v", "b", &b), snprintf(w, sizeof w, "%s=%d", k, b);
				else
					sd_bus_message_read(m, "v", "s", &vs), snprintf(w, sizeof w, "%s=%s", k, vs);
				av[n++] = strdup(w);
				sd_bus_message_exit_container(m);
			}
			sd_bus_message_exit_container(m);
		} else
			sd_bus_message_skip(m, NULL);
	}
	int fd[2];
	char out[4000] = "";
	if (pipe(fd))
		return -errno;
	pid_t pid = fork();
	if (!pid) {
		dup2(fd[1], 1), close(fd[0]), close(fd[1]);
		execvp(av[0], av);
		_exit(127);
	}
	close(fd[1]);
	for (ssize_t k; (k = read(fd[0], out + strlen(out), sizeof out - 1 - strlen(out))) > 0;)
		;
	close(fd[0]);
	waitpid(pid, NULL, 0);
	for (int i = 3; i < n; i++)
		free(av[i]);
	/* its answer: "gap MS" lines, then "ok", "ok SIGNATURE WORDS" or "error TEXT" */
	char *l = out;
	int ms;
	while (sscanf(l, "gap %d\n", &ms) == 1)
		gap_till = now() + ms / 1000.0, l = strchr(l, '\n') + 1;
	if (strncmp(l, "ok", 2))
		sd_bus_reply_method_errorf(m, UD ".Error.Failed", "%s", !strncmp(l, "error ", 6) ? l + 6 : "diskd.py failed");
	else {
		int a = 0, b = 0;
		char s[300] = "";
		if (!strncmp(l, "ok b ", 5))
			sd_bus_reply_method_return(m, "b", atoi(l + 5));
		else if (sscanf(l, "ok (bs) %d", &a) == 1)
			sd_bus_reply_method_return(m, "(bs)", a, "");
		else if (sscanf(l, "ok (bts) %d %d", &a, &b) == 2)
			sd_bus_reply_method_return(m, "(bts)", a, (uint64_t)b, "");
		else if (sscanf(l, "ok o %299s", s) == 1)
			sd_bus_reply_method_return(m, "o", s);
		else if (sscanf(l, "ok s %299[^\n]", s) == 1)
			sd_bus_reply_method_return(m, "s", s);
		else
			sd_bus_reply_method_return(m, "");
	}
	changed();
	return 1;
}

int main(int argc, char **argv)
{
	if (argc != 3 || sd_bus_open_system(&bus) < 0)
		return 1;
	script = argv[1], folder = argv[2];
	sd_bus_add_filter(bus, NULL, on_call, NULL);
	if (sd_bus_request_name(bus, UD, 0) < 0)
		return 1;
	double was = 0;
	for (;;) {
		int r = sd_bus_process(bus, NULL);
		if (r < 0)
			return 1;
		if (gap_till > was && now() >= gap_till)   /* (they're back: it's told) */
			was = gap_till, changed();
		if (r == 0)
			sd_bus_wait(bus, 20000);
	}
}
