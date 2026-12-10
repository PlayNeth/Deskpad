/* GTK's list of what was opened lately, read: the files' paths (their %-escapes undone) and when, newest first,
 * the ones gone since left out. */
#include "recent.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int recent_list(Recent *found, int max)
{
	char path[1024];
	const char *dh = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
	if (dh && *dh)
		snprintf(path, sizeof path, "%s/recently-used.xbel", dh);
	else
		snprintf(path, sizeof path, "%s/.local/share/recently-used.xbel", home ? home : "");
	FILE *f = fopen(path, "r");
	int nf = 0;
	char line[8192];
	while (f && max > 0 && fgets(line, sizeof line, f)) {
		char *b = strstr(line, "<bookmark ");
		if (!b)
			continue;
		char *h = strstr(b, "href=\"file://"), *m = strstr(b, "modified=\"");
		if (!h)
			continue;
		h += 13;
		char *he = strchr(h, '"');
		if (!he)
			continue;
		char p[2048], *o = p;   /* (%-escapes undone) */
		for (char *c = h; c < he && o < p + sizeof p - 1; c++) {
			unsigned v;
			if (*c == '%' && c + 2 < he && sscanf(c + 1, "%2x", &v) == 1 && v) {
				*o++ = (char)v;
				c += 2;
			} else
				*o++ = *c;
		}
		*o = 0;
		char when[40] = "";
		if (m) {
			m += 10;
			snprintf(when, sizeof when, "%.*s", (int)strcspn(m, "\""), m);
		}
		if (access(p, F_OK) != 0)
			continue;
		/* keep the newest ones (ISO dates compare as text) */
		int slot = -1;
		for (int i = 0; i < nf; i++)
			if (!strcmp(found[i].path, p))
				slot = i;
		if (slot < 0 && nf < max)
			slot = nf++;
		else if (slot < 0) {
			int oldest = 0;
			for (int i = 1; i < nf; i++)
				if (strcmp(found[i].when, found[oldest].when) < 0)
					oldest = i;
			if (strcmp(when, found[oldest].when) <= 0)
				continue;
			slot = oldest;
		} else if (strcmp(when, found[slot].when) <= 0)
			continue;
		snprintf(found[slot].path, sizeof found[slot].path, "%s", p);
		snprintf(found[slot].when, sizeof found[slot].when, "%s", when);
	}
	if (f)
		fclose(f);
	for (int i = 0; i < nf; i++)   /* (newest first) */
		for (int k = i + 1; k < nf; k++)
			if (strcmp(found[k].when, found[i].when) > 0) {
				Recent t = found[i];
				found[i] = found[k];
				found[k] = t;
			}
	return nf;
}
