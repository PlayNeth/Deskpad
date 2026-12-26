/* `xrandr --current`: "NAME connected [primary] WxH+X+Y ..." for each display, then its modes, one a line:
 * "   WxH   60.00*+  59.94 ..." (* the current rate, + the preferred one). */
#include "xrandr.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int xrandr_safe_name(const char *s)
{
	if (!*s)
		return 0;
	for (; *s; s++)
		if (!isalnum((unsigned char)*s) && *s != '-' && *s != '_' && *s != '.')
			return 0;
	return 1;
}

static int by_area(const void *a, const void *b)
{
	const Mode *x = a, *y = b;
	long ax = (long)x->w * x->h, ay = (long)y->w * y->h;
	return ax != ay ? (ax < ay ? -1 : 1) : x->w - y->w;
}

/* a mode's rates fastest first, each keeping its own mode name (a custom mode's isn't the standard one's) */
static void sort_rates(Mode *m)
{
	for (int i = 1; i < m->nrates; i++)
		for (int k = i; k > 0 && m->rates[k] > m->rates[k - 1]; k--) {
			double r = m->rates[k];
			char name[48];
			memcpy(name, m->names[k], sizeof name);
			m->rates[k] = m->rates[k - 1], m->rates[k - 1] = r;
			memcpy(m->names[k], m->names[k - 1], sizeof name);
			memcpy(m->names[k - 1], name, sizeof name);
		}
}

/* a mode line's rates, into the mode of its size (several lines can have one size: a custom mode's too) */
static void add_rates(Output *o, char *line)
{
	int w = 0, h = 0, n = 0;
	char size[48];
	if (sscanf(line, " %47s%n", size, &n) != 1)
		return;
	/* (interlaced modes, and names that don't say a size, left out of the list; the current one is known all the same) */
	int listed = sscanf(size, "%dx%d", &w, &h) == 2 && !strchr(size, 'i');
	Mode *m = NULL;
	for (int i = 0; listed && i < o->nmodes; i++)
		if (o->modes[i].w == w && o->modes[i].h == h)
			m = &o->modes[i];
	if (!m && listed) {
		if (o->nmodes == MAX_MODES)
			return;
		m = &o->modes[o->nmodes++];
		memset(m, 0, sizeof *m);
		m->w = w;
		m->h = h;
	}
	for (char *save = NULL, *t = strtok_r(line + n, " \t\n", &save); t; t = strtok_r(NULL, " \t\n", &save)) {
		double r = atof(t);
		if (r <= 0)
			continue;
		int dup = 0;
		for (int k = 0; m && k < m->nrates; k++)
			dup |= m->rates[k] > r - 0.005 && m->rates[k] < r + 0.005;
		if (m && !dup && m->nrates < MAX_RATES) {
			snprintf(m->names[m->nrates], sizeof m->names[0], "%s", size);
			m->rates[m->nrates++] = r;
		}
		if (strchr(t, '*')) {
			o->cur_rate = r;
			snprintf(o->cur_mode, sizeof o->cur_mode, "%s", size);
			if (listed)
				o->cur_w = w, o->cur_h = h;   /* (the mode's: a rotated or scaled display covers another size) */
		}
	}
}

int xrandr_query(Output *outs, int max)
{
	int n = 0;
	/* (--current: what the server knows already. Without it xrandr has every output looked at again, which on some
	   monitors takes a second or more, and the window waits for it) */
	FILE *p = popen("xrandr --current 2>/dev/null", "r");
	if (!p)
		return 0;
	char line[1024];
	Output *o = NULL;
	while (fgets(line, sizeof line, p)) {
		if (isspace((unsigned char)line[0])) {   /* a mode of the display above */
			if (o)
				add_rates(o, line);
			continue;
		}
		o = NULL;   /* a display, or the Screen line */
		char name[64], state[32];
		if (sscanf(line, "%63s %31s", name, state) != 2 || strcmp(state, "connected") || n == max ||
		    !xrandr_safe_name(name))
			continue;
		o = &outs[n++];
		memset(o, 0, sizeof *o);
		snprintf(o->name, sizeof o->name, "%s", name);
		o->connected = 1;
		o->primary = strstr(line, " primary ") != NULL;
		int w, h, x, y;
		const char *geo = strstr(line, " connected");
		if (geo) {
			geo += strlen(" connected");
			while (*geo == ' ' || *geo == '\t')
				geo++;
			if (!strncmp(geo, "primary ", 8)) {
				geo += 8;
				while (*geo == ' ' || *geo == '\t')
					geo++;
			}
			if (sscanf(geo, "%dx%d+%d+%d", &w, &h, &x, &y) == 4) {
				o->active = 1;
				o->cur_w = w;
				o->cur_h = h;
			}
		}
	}
	pclose(p);
	for (int i = 0; i < n; i++) {
		qsort(outs[i].modes, (size_t)outs[i].nmodes, sizeof *outs[i].modes, by_area);
		for (int k = 0; k < outs[i].nmodes; k++)
			sort_rates(&outs[i].modes[k]);
	}
	return n;
}
