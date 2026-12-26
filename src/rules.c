/* Per-application window rules (~/.config/deskpad/rules.conf): match by WM_CLASS (case-insensitive) to set
 * no_frame, always-on-top, initial virtual desktop, or initial monitor. */
#include "deskpad.h"
#include "winrules.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static WinRule rules[MAX_WIN_RULES];
static int nrules;

void rules_reload(void)
{
	nrules = winrules_read(rules, MAX_WIN_RULES);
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
	if (r->desktop < 0)
		c->desktop = -1;
	else if (r->desktop > 0 && r->desktop <= num_desktops)
		c->desktop = r->desktop - 1;
	if (r->monitor > 0 && r->monitor <= monitor_count() && !c->maximized && !c->fullscreen) {
		int ax, ay, aw, ah, l, ri, t, b;
		monitor_area(r->monitor - 1, &ax, &ay, &aw, &ah);
		frame_extents(c, &l, &ri, &t, &b);
		c->x = ax + (aw - c->w) / 2;
		c->y = ay + (ah - c->h) / 2;
		if (c->x - l < ax)
			c->x = ax + l;
		if (c->y - t < ay)
			c->y = ay + t;
	}
}
