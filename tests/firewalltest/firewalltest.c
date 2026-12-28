/* firewalltest FILE...: what the Firewall window makes of the helper's answer in each, a line for the state and one for each
 * rule and program; and which ports and addresses it takes ("ports TEXT", "from TEXT": 1 or 0) */
#include "ufw.h"
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
	static char t[1 << 20];
	static Ufw u;
	for (int i = 1; i < argc; i++) {
		if (i + 1 < argc && (!strcmp(argv[i], "ports") || !strcmp(argv[i], "from"))) {
			int ports = *argv[i] == 'p';
			i++;
			printf("%s = %d\n", argv[i], ports ? ufw_ports_ok(argv[i]) : ufw_address_ok(argv[i]));
			continue;
		}
		FILE *f = fopen(argv[i], "r");
		size_t n = f ? fread(t, 1, sizeof t - 1, f) : 0;
		if (f)
			fclose(f);
		t[n] = 0;
		int ok = ufw_read(&u, t);
		printf("%s: read %d active %d in %d out %d log %d, %d rules, %d programs%s%s\n", strrchr(argv[i], '/') + 1, ok, u.active, u.in, u.out, u.log, u.nrules, u.napps, *u.other ? ", also " : "", u.other);
		for (int k = 0; k < u.nrules && k < 40; k++)
			printf("  %d|%s|%s|%s|%s|%s\n", u.rules[k].number, u.rules[k].to, u.rules[k].action, (const char *[]){"in", "out", "through"}[u.rules[k].way],
			       u.rules[k].from, u.rules[k].number ? "" : u.rules[k].line);
		for (int k = 0; k < u.napps; k++)
			printf("  app %s\n", u.apps[k]);
	}
	return 0;
}
