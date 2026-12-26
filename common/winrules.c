/* The rules for programs' windows: rules.conf read and written. */
#include "winrules.h"
#include "config.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

static int yes(const char *v)
{
	return !strcasecmp(v, "true") || !strcmp(v, "1");
}

int winrules_read(WinRule *out, int max)
{
	char path[1024], line[256];
	config_path(path, sizeof path, "rules.conf");
	FILE *f = fopen(path, "re");
	if (!f)
		return 0;
	int n = 0;
	WinRule *cur = NULL;
	while (fgets(line, sizeof line, f)) {
		char *s = trimmed(line);
		if (!*s || *s == '#' || *s == ';')
			continue;
		if (*s == '[') {
			char *end = strchr(s + 1, ']');
			cur = end && n < max ? &out[n++] : NULL;
			if (cur) {
				*cur = (WinRule){.no_frame = -1, .above = -1};
				text_whole(cur->cls, sizeof cur->cls, s + 1, (size_t)(end - s - 1));
			}
			continue;
		}
		char *eq = strchr(s, '=');
		if (!cur || !eq)
			continue;
		*eq = 0;
		const char *k = trimmed(s), *v = trimmed(eq + 1);
		if (!strcasecmp(k, "no_frame"))
			cur->no_frame = yes(v);
		else if (!strcasecmp(k, "above"))
			cur->above = yes(v);
		else if (!strcasecmp(k, "desktop"))
			cur->desktop = !strcasecmp(v, "all") ? -1 : imax(-1, atoi(v));
		else if (!strcasecmp(k, "monitor"))
			cur->monitor = imax(0, atoi(v));
	}
	fclose(f);
	return n;
}

int winrules_write(const WinRule *rules, int n)
{
	char path[1024];
	config_path(path, sizeof path, "rules.conf");
	Saving s;
	if (save_open(&s, path) != 0)
		return -1;
	fprintf(s.f, "# Per-application window rules (matched by WM_CLASS)\n");
	for (int i = 0; i < n; i++) {
		fprintf(s.f, "[%s]\n", rules[i].cls);
		if (rules[i].no_frame >= 0)
			fprintf(s.f, "no_frame = %s\n", rules[i].no_frame ? "true" : "false");
		if (rules[i].above >= 0)
			fprintf(s.f, "above = %s\n", rules[i].above ? "true" : "false");
		if (rules[i].desktop == -1)
			fprintf(s.f, "desktop = all\n");
		else if (rules[i].desktop >= 1)
			fprintf(s.f, "desktop = %d\n", rules[i].desktop);
		if (rules[i].monitor >= 1)
			fprintf(s.f, "monitor = %d\n", rules[i].monitor);
	}
	return save_close(&s);
}
