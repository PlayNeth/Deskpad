/* ufw's listings read (ufw.h). */
#define _GNU_SOURCE
#include "ufw.h"
#include "util.h"

#include <arpa/inet.h>
#include <strings.h>

static const char *const pol_id[3] = {"allow", "deny", "reject"};

static void keep(char *out, size_t n, const char *s, size_t len)   /* (whole characters: a comment is in any language) */
{
	text_whole(out, n, s, len);
}

/* what's at its end, " (log, out)" say, and " # a comment": the direction's a column of its own, the rest stays with where
   it's from */
static void rule_from(Rule *r, char *from, const char *comment)
{
	char extra[24] = "";
	size_t l = strlen(from);
	char *par = strrchr(from, '(');
	if (l && from[l - 1] == ')' && par && (!strncmp(par, "(log", 4) || !strcmp(par, "(out)"))) {
		setf(extra, sizeof extra, "%s", !strncmp(par, "(log-all", 8) ? " (log-all)" : !strncmp(par, "(log", 4) ? " (log)" : "");
		*par = 0;
	}
	char t[640];
	setf(t, sizeof t, "%s%s%s%s", trimmed(from), extra, *comment ? " " : "", comment);
	keep(r->from, sizeof r->from, t, strlen(t));
}

/* "[ 3] 25    DENY OUT    Anywhere    (out)": a rule of "status numbered" */
static void numbered(Ufw *u, const char *text)
{
	static const char *const acts[] = {" ALLOW ", " DENY ", " REJECT ", " LIMIT "};
	char line[sizeof u->rules->line];
	const char *end = strchr(text, ']');
	if (u->nrules == MAX_RULES || text[0] != '[' || !end || strlen(text) >= sizeof line)
		return;
	Rule *r = &u->rules[u->nrules];
	memset(r, 0, sizeof *r);
	snprintf(r->line, sizeof r->line, "%s", text);
	snprintf(line, sizeof line, "%s", end + 1);
	r->number = atoi(text + 1);
	char *comment = strstr(line, " # ");   /* (first: there may be anything in it) */
	if (comment)
		*comment++ = 0;
	char *act = NULL, *a;
	size_t al = 0;
	for (size_t i = 0; i < LEN(acts); i++)
		if ((a = strstr(line, acts[i])) && (!act || a < act))
			act = a, al = strlen(acts[i]);
	if (!act || r->number < 1)
		return;
	*act = 0;
	char *to = trimmed(line), *rest = trimmed(act + al);
	keep(r->to, sizeof r->to, to, strlen(to));
	snprintf(r->action, sizeof r->action, "%.*s", (int)al - 2, act + 1);
	size_t w = strcspn(rest, " ");
	r->way = w == 3 && !strncmp(rest, "OUT", 3) ? TO_OUT : w == 3 && !strncmp(rest, "FWD", 3) ? TO_THROUGH : TO_IN;
	if (r->way != TO_IN || (w == 2 && !strncmp(rest, "IN", 2)))
		rest += w;
	rule_from(r, rest, comment ? trimmed(comment) : "");
	u->nrules++;
}

/* the next word of a command (a name in quotes: one); NULL at its end */
static char *word(char **p)
{
	char *s = *p + strspn(*p, " "), *e;
	if (!*s)
		return NULL;
	if (*s == '\'')
		e = strchrnul(++s, '\'');
	else
		e = s + strcspn(s, " ");
	*p = *e ? e + 1 : e;
	*e = 0;
	return s;
}

/* one of "show added", as it was typed (what there is with the firewall off): "ufw allow 22/tcp",
   "ufw route deny in on eth0 out on eth1 from 10.0.0.0/8 to any port 80 proto tcp comment 'x'" */
static void added(Ufw *u, const char *text)
{
	char line[sizeof u->rules->line], *p = line, *t;
	if (u->nrules == MAX_RULES || strncmp(text, "ufw ", 4) || strlen(text) >= sizeof line)
		return;
	Rule *r = &u->rules[u->nrules];
	memset(r, 0, sizeof *r);
	snprintf(r->line, sizeof r->line, "%s", text + 4);
	snprintf(line, sizeof line, "%s", text + 4);
	char *comment = strstr(line, " comment '");
	if (comment)
		*comment = 0, comment += 10, comment[strcspn(comment, "'")] = 0;
	char *place[2] = {"Anywhere", "Anywhere"}, *port[2] = {"", ""}, *proto = "", *on[2] = {"", ""}, *log = "";
	int dir = TO_IN, at = -1;
	if ((t = word(&p)) && !strcmp(t, "route"))
		dir = TO_THROUGH, t = word(&p);
	if (!t)
		return;
	for (size_t i = 0; t[i] && i < sizeof r->action - 1; i++)   /* (as the other listing has it) */
		r->action[i] = (char)toupper((unsigned char)t[i]);
	while ((t = word(&p))) {
		if (!strcmp(t, "in") || !strcmp(t, "out")) {
			at = *t == 'o';
			if (at && dir == TO_IN)
				dir = TO_OUT;
		} else if (!strcmp(t, "on") && at >= 0)
			on[at] = (t = word(&p)) ? t : "";
		else if (!strcmp(t, "log") || !strcmp(t, "log-all"))
			log = t;
		else if (!strcmp(t, "from") || !strcmp(t, "to")) {
			at = *t == 'f';   /* (0: where to, 1: where from) */
			t = word(&p);
			if (t && strcmp(t, "any"))
				place[at] = t;
		} else if ((!strcmp(t, "port") || !strcmp(t, "app")) && at >= 0)
			port[at] = (t = word(&p)) ? t : "";
		else if (!strcmp(t, "proto"))
			proto = (t = word(&p)) ? t : "";
		else
			port[0] = t;   /* ("allow 22/tcp", "allow OpenSSH") */
	}
	char out[2][256];
	for (int i = 0; i < 2; i++) {
		int here = strcmp(place[i], "Anywhere") != 0;
		/* (the interface: beside the side ufw's other listing has it on) */
		const char *card = dir == TO_THROUGH ? on[!i] : i ? on[1] : on[0];
		setf(out[i], sizeof out[i], "%s%s%s%s%s%s%s", *port[i] && !here ? "" : place[i], *port[i] && here ? " " : "", port[i],
		     *port[i] && *proto ? "/" : "", *port[i] ? proto : "", *card ? " on " : "", card);
	}
	if (!*port[0] && !*port[1] && *proto)
		setf(out[0] + strlen(out[0]), sizeof out[0] - strlen(out[0]), "/%s", proto);
	r->way = dir;
	keep(r->to, sizeof r->to, out[0], strlen(out[0]));
	char from[640];
	setf(from, sizeof from, "%s%s%s%s%s%s", out[1], *log ? " (" : "", log, *log ? ")" : "", comment ? " # " : "", comment ? comment : "");
	keep(r->from, sizeof r->from, from, strlen(from));
	u->nrules++;
}

static int policy(const char *line, const char *which)   /* ("Default: deny (incoming), allow (outgoing), ...") */
{
	const char *w = strstr(line, which);
	for (int i = 0; w && i < 3; i++) {
		size_t l = strlen(pol_id[i]);
		if (w - line > (long)l && !strncmp(w - l, pol_id[i], l))
			return i;
	}
	return -1;
}

int ufw_read(Ufw *u, const char *out)
{
	enum { STATE, NUMBERED, ADDED, APPS } part = STATE;
	int told = 0, pol;
	memset(u, 0, sizeof *u);
	u->in = 1;
	char *copy = strdup(out);
	for (char *save = NULL, *line = copy ? strtok_r(copy, "\n", &save) : NULL; line; line = strtok_r(NULL, "\n", &save)) {
		if (!strcmp(line, "--numbered--"))
			part = NUMBERED;
		else if (!strcmp(line, "--added--"))
			part = ADDED;
		else if (!strcmp(line, "--apps--"))
			part = APPS;
		else if (part == STATE && !strncmp(line, "Other: ", 7)) {   /* (firewalld first: it's the one that has a window) */
			if (!*u->other)
				setf(u->other, sizeof u->other, "%s", line + 7);
		} else if (part == NUMBERED)
			numbered(u, line);
		else if (part == ADDED)
			added(u, line);
		else if (part == APPS) {
			if (line[0] == ' ' && u->napps < MAX_APPS && strlen(trimmed(line)) < sizeof u->apps[0])
				snprintf(u->apps[u->napps++], sizeof u->apps[0], "%s", trimmed(line));
		} else if (!strncmp(line, "Status: ", 8))
			told = 1, u->active = !strncmp(line + 8, "active", 6);
		else if (!strncmp(line, "Logging: ", 9))
			u->log = !strncmp(line + 9, "off", 3) ? 0 : strstr(line, "(medium)") ? 2 : strstr(line, "(high)") || strstr(line, "(full)") ? 3 : 1;
		else if (!strncmp(line, "Default: ", 9)) {
			u->in = (pol = policy(line, " (incoming)")) >= 0 ? pol : u->in;
			u->out = (pol = policy(line, " (outgoing)")) >= 0 ? pol : u->out;
		}
	}
	free(copy);
	return told;
}

int ufw_ports_ok(const char *s)
{
	int many = 0;
	for (;;) {
		long from = 0;
		for (int part = 0;; part++) {
			char *end;
			long v = isdigit((unsigned char)*s) ? strtol(s, &end, 10) : 0;
			if (v < 1 || v > 65535 || part > 1 || (part && v <= from) || ++many > 15)
				return 0;
			from = v, s = end;
			if (*s != ':')
				break;
			s++;
		}
		if (!*s)
			return 1;
		if (*s++ != ',')
			return 0;
	}
}

int ufw_address_ok(const char *s)
{
	char a[80];
	unsigned char b[16];
	if (!strcmp(s, "any"))
		return 1;
	if (strlen(s) >= sizeof a)
		return 0;
	snprintf(a, sizeof a, "%s", s);
	char *net = strchr(a, '/');
	if (net)
		*net++ = 0;
	int four = inet_pton(AF_INET, a, b) == 1;
	if (!four && inet_pton(AF_INET6, a, b) != 1)
		return 0;
	if (!net || (four && strchr(net, '.')))
		return !net || inet_pton(AF_INET, net, b) == 1;   /* (/255.255.255.0) */
	return *net && strlen(net) <= 3 && strspn(net, "0123456789") == strlen(net) && atoi(net) <= (four ? 32 : 128);
}
