/* What deskpad-firewall-helper answers, read: ufw's own listings; and what may be typed in Add a Port. */
#ifndef DESKPAD_FIREWALL_UFW_H
#define DESKPAD_FIREWALL_UFW_H

#include <stddef.h>

#define MAX_RULES 512
#define MAX_APPS 128

enum { TO_IN, TO_OUT, TO_THROUGH };   /* (through: what this computer passes on, as a router) */

typedef struct {
	int number;             /* its place in "status numbered"; 0: the firewall's off, and it's known by its line alone */
	int way;
	char to[96], action[24], from[160];
	char line[512];         /* as ufw has it: what's asked to be deleted, so it's that one that goes */
} Rule;

typedef struct {
	int active, in, out, log;   /* (in, out: 0 allow, 1 deny, 2 reject; log: 0 off, low, medium, 3 high) */
	Rule rules[MAX_RULES];
	int nrules;
	char apps[MAX_APPS][64];
	int napps;
	char other[16];         /* another firewall that's on (firewalld, nftables, iptables), "": none. Known without ufw too */
} Ufw;

int ufw_read(Ufw *u, const char *out);   /* 0 when it isn't an answer of its */
/* a port (22), a range (5000:5010) or several (80,443; 15 at the most, a range being two: iptables' rule) */
int ufw_ports_ok(const char *s);
int ufw_address_ok(const char *s);       /* an address or a network, IPv4 or IPv6, or "any" */

#endif
