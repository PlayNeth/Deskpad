/* GTK's list of what was opened lately, read: the files' paths (their %-escapes undone) and when, newest first,
 * the ones gone since left out. */
#define _GNU_SOURCE
#include "recent.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static void xbel_path(char *path, size_t n)
{
	const char *dh = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
	if (dh && *dh)
		snprintf(path, n, "%s/recently-used.xbel", dh);
	else
		snprintf(path, n, "%s/.local/share/recently-used.xbel", home ? home : "");
}

/* an href's path, its %-escapes undone */
static void href_path(const char *h, const char *he, char *p, size_t n)
{
	char *o = p;
	for (const char *c = h; c < he && o < p + n - 1; c++) {
		unsigned v;
		if (*c == '%' && c + 2 < he && sscanf(c + 1, "%2x", &v) == 1 && v) {
			*o++ = (char)v;
			c += 2;
		} else
			*o++ = *c;
	}
	*o = 0;
}

/* the newest of what's found kept, max of them, newest first */
static void keep_newest(Recent *found, int *nf, int max, const char *p, const char *when)
{
	int slot = -1;
	for (int i = 0; i < *nf; i++)
		if (!strcmp(found[i].path, p))
			slot = i;
	if (slot < 0 && *nf < max)
		slot = (*nf)++;
	else if (slot < 0) {
		int oldest = 0;
		for (int i = 1; i < *nf; i++)
			if (strcmp(found[i].when, found[oldest].when) < 0)
				oldest = i;
		if (strcmp(when, found[oldest].when) <= 0)
			return;
		slot = oldest;
	} else if (strcmp(when, found[slot].when) <= 0)
		return;
	snprintf(found[slot].path, sizeof found[slot].path, "%s", p);
	snprintf(found[slot].when, sizeof found[slot].when, "%s", when);
}

static void sort_newest(Recent *found, int nf)
{
	for (int i = 0; i < nf; i++)
		for (int k = i + 1; k < nf; k++)
			if (strcmp(found[k].when, found[i].when) > 0) {
				Recent t = found[i];
				found[i] = found[k];
				found[k] = t;
			}
}

/* the file, whole (NULL: none, or too big) */
static char *read_all(const char *path, size_t *len)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return NULL;
	struct stat st;
	char *buf = NULL;
	if (fstat(fileno(f), &st) == 0 && S_ISREG(st.st_mode) && st.st_size < (8 << 20) &&
	    (buf = malloc((size_t)st.st_size + 1))) {
		*len = fread(buf, 1, (size_t)st.st_size, f);
		buf[*len] = 0;
	}
	fclose(f);
	return buf;
}

/* does an exec="..." (XML-escaped) start with this program? ("&apos;deskpad-notepad %u&apos;", "/usr/bin/gedit %U") */
static int exec_is(const char *e, const char *ee, const char *bin)
{
	char cmd[512];
	size_t o = 0;
	for (const char *c = e; c < ee && o + 1 < sizeof cmd;) {   /* (its entities undone, quotes dropped) */
		if (!strncmp(c, "&apos;", 6) || !strncmp(c, "&quot;", 6)) {
			c += 6;
			continue;
		}
		if (!strncmp(c, "&amp;", 5)) {
			cmd[o++] = '&', c += 5;
			continue;
		}
		if (*c == '\'' || *c == '"') {
			c++;
			continue;
		}
		cmd[o++] = *c++;
	}
	cmd[o] = 0;
	cmd[strcspn(cmd, " \t")] = 0;
	const char *base = strrchr(cmd, '/');
	return !strcmp(base ? base + 1 : cmd, bin);
}

int recent_list_for(const char *bin, Recent *found, int max)
{
	char path[1024];
	xbel_path(path, sizeof path);
	size_t len = 0;
	char *text = read_all(path, &len);
	int nf = 0;
	for (char *b = text; b && max > 0 && (b = strstr(b, "<bookmark "));) {
		char *end = strstr(b, "</bookmark>"), *close = strstr(b, ">");
		if (!end || !close)
			break;
		char *h = strstr(b, "href=\"file://"), *m = strstr(b, "modified=\"");
		int mine = 0;
		for (char *e = b; !mine && (e = strstr(e, "<bookmark:application ")) && e < end; e++) {
			char *x = strstr(e, "exec=\"");
			char *xe = x ? strchr(x + 6, '"') : NULL;
			if (x && xe && xe < end)
				mine = exec_is(x + 6, xe, bin);
		}
		if (mine && h && h < close) {
			h += 13;
			char *he = strchr(h, '"'), p[2048], when[40] = "";
			if (he) {
				href_path(h, he, p, sizeof p);
				if (m && m < close)
					snprintf(when, sizeof when, "%.*s", (int)strcspn(m + 10, "\""), m + 10);
				if (access(p, F_OK) == 0)
					keep_newest(found, &nf, max, p, when);
			}
		}
		b = end + 11;
	}
	free(text);
	sort_newest(found, nf);
	return nf;
}

/* written into an attribute: & < > " ' escaped */
static void xml_attr(FILE *f, const char *s)
{
	for (; *s; s++)
		switch (*s) {
		case '&': fputs("&amp;", f); break;
		case '<': fputs("&lt;", f); break;
		case '>': fputs("&gt;", f); break;
		case '"': fputs("&quot;", f); break;
		case '\'': fputs("&apos;", f); break;
		default: fputc(*s, f);
		}
}

void recent_note(const char *path, const char *app, const char *exec)
{
	char real[4096], uri[12300], xbel[1024], tmp[1100], now[40];
	if (!path || !realpath(path, real))
		return;
	size_t o = 0;
	o += (size_t)snprintf(uri, sizeof uri, "file://");
	for (const unsigned char *c = (const unsigned char *)real; *c && o + 4 < sizeof uri; c++)
		if ((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || strchr("/-._~", *c))
			uri[o++] = (char)*c;
		else
			o += (size_t)snprintf(uri + o, sizeof uri - o, "%%%02X", *c);
	uri[o] = 0;
	time_t t = time(NULL);
	struct tm tm;
	gmtime_r(&t, &tm);
	strftime(now, sizeof now, "%Y-%m-%dT%H:%M:%SZ", &tm);
	xbel_path(xbel, sizeof xbel);
	size_t len = 0;
	char *text = read_all(xbel, &len);
	/* the bookmark this file had, and the rest kept as they are */
	char *start = NULL, *stop = NULL;
	char find[12400];
	snprintf(find, sizeof find, "<bookmark href=\"%s\"", uri);
	if (text && (start = strstr(text, find))) {
		while (start > text && start[-1] != '\n')   /* (its line's indent with it) */
			start--;
		stop = strstr(start, "</bookmark>");
		if (stop) {
			stop += 11;
			if (*stop == '\n')
				stop++;
		} else
			start = NULL;
	}
	char *tail = text ? strstr(text, "</xbel>") : NULL;
	snprintf(tmp, sizeof tmp, "%s.tmp", xbel);
	FILE *f = fopen(tmp, "w");
	if (!f) {
		free(text);
		return;
	}
	if (!text || !tail) {
		fputs("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<xbel version=\"1.0\"\n"
		      "      xmlns:bookmark=\"http://www.freedesktop.org/standards/desktop-bookmarks\"\n"
		      "      xmlns:mime=\"http://www.freedesktop.org/standards/shared-mime-info\"\n>\n", f);
	} else if (start && start < tail) {   /* (everything but its old bookmark, up to the end) */
		fwrite(text, 1, (size_t)(start - text), f);
		fwrite(stop, 1, (size_t)(tail - stop), f);
	} else
		fwrite(text, 1, (size_t)(tail - text), f);
	fprintf(f, "  <bookmark href=\"%s\" added=\"%s\" modified=\"%s\" visited=\"%s\">\n", uri, now, now, now);
	fputs("    <info>\n      <metadata owner=\"http://freedesktop.org\">\n"
	      "        <bookmark:applications>\n          <bookmark:application name=\"", f);
	xml_attr(f, app);
	fputs("\" exec=\"", f);
	xml_attr(f, exec);
	fprintf(f, "\" modified=\"%s\" count=\"1\"/>\n", now);
	for (char *ln = start; start && ln && ln < stop;) {   /* (the other programs that opened it, kept) */
		char *nl = memchr(ln, '\n', (size_t)(stop - ln));
		size_t l = nl ? (size_t)(nl - ln) + 1 : (size_t)(stop - ln);
		char *e = memmem(ln, l, "<bookmark:application ", 22);
		if (e) {
			char mine[300];
			snprintf(mine, sizeof mine, "name=\"%.250s\"", app);
			if (!memmem(ln, l, mine, strlen(mine)))
				fwrite(ln, 1, l, f);
		}
		ln = nl ? nl + 1 : NULL;
	}
	fputs("        </bookmark:applications>\n      </metadata>\n    </info>\n  </bookmark>\n</xbel>\n", f);
	free(text);
	if (fclose(f) == 0)
		rename(tmp, xbel);
	else
		unlink(tmp);
}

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

/* ---------- the folders gone to lately ---------- */

static void history_path(char *out, size_t n)
{
	const char *d = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
	if (d && *d)
		snprintf(out, n, "%s/deskpad/explorer-history", d);
	else
		snprintf(out, n, "%s/.local/share/deskpad/explorer-history", home ? home : ".");
}

int folder_history(char **out, int max)
{
	char p[4096], line[4200];
	history_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	int n = 0;
	while (f && n < max && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\n")] = 0;
		if (line[0] == '/' && (out[n] = strdup(line)))
			n++;
	}
	if (f)
		fclose(f);
	return n;
}

void folder_history_note(const char *path)
{
	if (path[0] != '/' || strchr(path, '\n'))
		return;
	char *h[FOLDER_HISTORY_MAX];
	int n = folder_history(h, FOLDER_HISTORY_MAX);
	if (n && !strcmp(h[0], path)) {   /* (first already: nothing to write) */
		for (int i = 0; i < n; i++)
			free(h[i]);
		return;
	}
	char p[4096], tmp[4200];
	history_path(p, sizeof p);
	for (char *c = p + 1; *c; c++)   /* (its folders made as needed) */
		if (*c == '/') {
			*c = 0;
			mkdir(p, 0755);
			*c = '/';
		}
	snprintf(tmp, sizeof tmp, "%s.%d", p, (int)getpid());
	FILE *f = fopen(tmp, "w");
	if (f) {
		int k = 1;
		fprintf(f, "%s\n", path);
		for (int i = 0; i < n && k < FOLDER_HISTORY_MAX; i++)
			if (strcmp(h[i], path))
				fprintf(f, "%s\n", h[i]), k++;
		if (fclose(f) == 0)
			rename(tmp, p);
		else
			unlink(tmp);
	}
	for (int i = 0; i < n; i++)
		free(h[i]);
}
