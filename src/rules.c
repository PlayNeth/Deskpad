/* Per-application window rules (~/.config/deskpad/rules.conf): match by WM_CLASS (case-insensitive) to set
 * no_frame, always-on-top, initial virtual desktop, or initial monitor. */
#include "deskpad.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_RULES 128

typedef struct {
	char cls[64];
	int no_frame;   /* -1 unset, 0 force frame, 1 no frame */
	int above;      /* -1 unset, 0 no, 1 always on top */
	int desktop;    /* -2 unset, -1 all desktops, 0..8 specific desktop */
	int monitor;    /* -1 unset, 0..N monitor index */
} WinRule;

static WinRule rules[MAX_RULES];
static int nrules;

void rules_reload(void)
{
	nrules = 0;
	char path[1024], line[256];
	config_path(path, sizeof path, "rules.conf");
	FILE *f = fopen(path, "r");
	if (!f)
		return;
	WinRule *cur = NULL;
	while (fgets(line, sizeof line, f)) {
		char *s = line;
		while (*s == ' ' || *s == '\t')
			s++;
		s[strcspn(s, "\r\n")] = 0;
		if (!*s || *s == '#' || *s == ';')
			continue;
		if (*s == '[') {
			char *end = strchr(s + 1, ']');
			if (!end || nrules >= MAX_RULES) {
				cur = NULL;
				continue;
			}
			*end = 0;
			cur = &rules[nrules++];
			memset(cur, 0, sizeof *cur);
			snprintf(cur->cls, sizeof cur->cls, "%s", s + 1);
			cur->no_frame = -1;
			cur->above = -1;
			cur->desktop = -2;
			cur->monitor = -1;
			continue;
		}
		if (!cur)
			continue;
		char *eq = strchr(s, '=');
		if (!eq)
			continue;
		*eq = 0;
		char *k = s, *v = eq + 1;
		char *ke = eq;
		while (ke > k && (ke[-1] == ' ' || ke[-1] == '\t'))
			*--ke = 0;
		while (*v == ' ' || *v == '\t')
			v++;
		char *ve = v + strlen(v);
		while (ve > v && (ve[-1] == ' ' || ve[-1] == '\t' || ve[-1] == '\r' || ve[-1] == '\n'))
			*--ve = 0;
		if (!strcasecmp(k, "no_frame"))
			cur->no_frame = !strcasecmp(v, "true") || !strcmp(v, "1") ? 1 : 0;
		else if (!strcasecmp(k, "above"))
			cur->above = !strcasecmp(v, "true") || !strcmp(v, "1") ? 1 : 0;
		else if (!strcasecmp(k, "desktop")) {
			if (!strcasecmp(v, "all") || !strcmp(v, "-1"))
				cur->desktop = -1;
			else {
				int d = atoi(v);
				if (d >= 1 && d <= 9)
					cur->desktop = d - 1;
			}
		} else if (!strcasecmp(k, "monitor")) {
			int m = atoi(v);
			if (m >= 1)
				cur->monitor = m - 1;
		}
	}
	fclose(f);
}

static const WinRule *match_rule(Window w)
{
	if (!nrules)
		return NULL;
	XClassHint ch = {0};
	if (!XGetClassHint(dpy, w, &ch))
		return NULL;
	const WinRule *found = NULL;
	for (int i = 0; i < nrules; i++) {
		if ((ch.res_class && !strcasecmp(rules[i].cls, ch.res_class)) ||
		    (ch.res_name && !strcasecmp(rules[i].cls, ch.res_name))) {
			found = &rules[i];
			break;
		}
	}
	if (ch.res_name)
		XFree(ch.res_name);
	if (ch.res_class)
		XFree(ch.res_class);
	return found;
}

int rules_no_frame(Window w)
{
	const WinRule *r = match_rule(w);
	return r ? r->no_frame : -1;
}

void rules_apply(Client *c)
{
	const WinRule *r = match_rule(c->win);
	if (!r)
		return;
	if (r->above >= 0)
		c->above = r->above;
	if (r->desktop >= -1) {
		if (r->desktop < 0)
			c->desktop = -1;
		else if (r->desktop < num_desktops)
			c->desktop = r->desktop;
	}
	if (r->monitor >= 0 && r->monitor < monitor_count() && !c->maximized && !c->fullscreen) {
		int ax, ay, aw, ah, l, ri, t, b;
		monitor_area(r->monitor, &ax, &ay, &aw, &ah);
		frame_extents(c, &l, &ri, &t, &b);
		c->x = ax + (aw - c->w) / 2;
		c->y = ay + (ah - c->h) / 2;
		if (c->x - l < ax)
			c->x = ax + l;
		if (c->y - t < ay)
			c->y = ay + t;
	}
}
