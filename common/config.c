#include "config.h"
#include "util.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

/* every line kept as it was; the parsed ones also know their section, key and value */
typedef struct {
	char *text;              /* the line as written (rebuilt when its value changes) */
	char *section, *key, *value;   /* key/value: NULL for headers, comments and blanks */
} Line;

struct Config {
	Line *lines;
	int n, cap;
	int unread;              /* (the file's there, but not all of it could be read) */
};

char *config_read_text(const char *path, size_t max)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return NULL;
	size_t cap = max < 4096 ? max : 4096, n = 0, got;
	char *buf = malloc(cap + 1);
	while (buf && (got = fread(buf + n, 1, cap - n, f)) > 0)
		if ((n += got) == cap && cap < max) {   /* (full: twice as big, up to max) */
			size_t nc = cap > max / 2 ? max : cap * 2;
			char *nb = realloc(buf, nc + 1);
			if (!nb) {
				free(buf);
				buf = NULL;
				break;
			}
			buf = nb, cap = nc;
		} else if (n == cap)
			break;
	fclose(f);
	if (buf)
		buf[n] = 0;
	return buf;
}

/* $`var`/<sub>, else ~/<under>/<sub>; sub "": the folder itself */
static void user_file(char *out, size_t n, const char *var, const char *under, const char *sub)
{
	const char *set = getenv(var), *home = getenv("HOME");
	const char *sep = *sub ? "/" : "";
	if (set && *set == '/')
		snprintf(out, n, "%s%s%s", set, sep, sub);
	else
		snprintf(out, n, "%s/%s%s%s", home && *home ? home : "/tmp", under, sep, sub);
}

void config_user_file(char *out, size_t n, const char *sub) { user_file(out, n, "XDG_CONFIG_HOME", ".config", sub); }
void config_data_path(char *out, size_t n, const char *sub) { user_file(out, n, "XDG_DATA_HOME", ".local/share", sub); }
void config_cache_path(char *out, size_t n, const char *sub) { user_file(out, n, "XDG_CACHE_HOME", ".cache", sub); }

void config_path(char *out, size_t n, const char *file)
{
	char sub[512];
	snprintf(sub, sizeof sub, "deskpad/%s", file);
	config_user_file(out, n, sub);
}

void config_state_path(char *out, size_t n, const char *file)
{
	char sub[512];
	snprintf(sub, sizeof sub, "deskpad/%s", file);
	user_file(out, n, "XDG_STATE_HOME", ".local/state", sub);
}

int config_data_dirs(char (*out)[512], int max, const char *sub)
{
	int n = 0;
	const char *dd = getenv("XDG_DATA_DIRS");
	char list[4096];
	if (max > 0)
		config_data_path(out[n++], sizeof *out, sub);
	snprintf(list, sizeof list, "%s", dd && *dd ? dd : "/usr/local/share:/usr/share");
	for (char *save = NULL, *d = strtok_r(list, ":", &save); d && n < max; d = strtok_r(NULL, ":", &save))
		if (*d == '/')
			snprintf(out[n++], sizeof *out, "%s%s%s", d, *sub ? "/" : "", sub);
	return n;
}

static void add(Config *c, Line l)
{
	if (c->n == c->cap) {
		int cap = c->cap ? c->cap * 2 : 32;
		Line *nl = realloc(c->lines, (size_t)cap * sizeof *nl);
		if (!nl) {
			perror("deskpad");
			exit(1);
		}
		c->lines = nl;
		c->cap = cap;
	}
	c->lines[c->n++] = l;
}

/* a value as written: a line break or any other control character can't be kept on its line, so it's written as \n,
   \t, \r or \xHH, and a backslash as \\; so is a space at either end (malloc'd) */
char *config_escaped(const char *v)
{
	char *out = malloc(strlen(v) * 4 + 1), *o = out;
	if (!out) {
		perror("deskpad");
		exit(1);
	}
	for (const unsigned char *s = (const unsigned char *)v; *s; s++)
		if (*s == '\\')
			*o++ = '\\', *o++ = '\\';
		else if (*s == '\n')
			*o++ = '\\', *o++ = 'n';
		else if (*s == '\t')
			*o++ = '\\', *o++ = 't';
		else if (*s == '\r')
			*o++ = '\\', *o++ = 'r';
		else if (*s < 0x20 || *s == 0x7f || (*s == ' ' && (s == (const unsigned char *)v || !s[1])))   /* (a space it begins or ends with: those round it aren't its own) */
			o += sprintf(o, "\\x%02x", *s);
		else
			*o++ = (char)*s;
	*o = 0;
	return out;
}

/* ...and read back, in place (any other backslash is kept as it is: files written before these escapes) */
static char *decode(char *v)
{
	char *o = v;
	for (char *s = v; *s; s++) {
		if (*s != '\\' || !s[1]) {
			*o++ = *s;
			continue;
		}
		char c = s[1];
		if (c == '\\' || c == 'n' || c == 't' || c == 'r') {
			*o++ = c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : '\\';
			s++;
		} else if (c == 'x' && isxdigit((unsigned char)s[2]) && isxdigit((unsigned char)s[3])) {
			char hex[3] = {s[2], s[3], 0};
			*o++ = (char)strtol(hex, NULL, 16);
			s += 3;
		} else
			*o++ = *s;
	}
	*o = 0;
	return v;
}

/* the name between a header's brackets, as config_load reads it ("" when the line isn't one) */
static void header_name(const char *text, char *out, size_t n)
{
	while (isspace((unsigned char)*text))
		text++;
	const char *e = *text == '[' ? strchr(text, ']') : NULL;
	if (!e) {
		*out = 0;
		return;
	}
	for (text++; text < e && isspace((unsigned char)*text); text++)
		;
	while (e > text && isspace((unsigned char)e[-1]))
		e--;
	snprintf(out, n, "%.*s", (int)(e - text), text);
}

Config *config_load(const char *path)
{
	Config *c = calloc(1, sizeof *c);
	if (!c) {
		perror("deskpad");
		exit(1);
	}
	FILE *f = fopen(path, "r");
	if (!f) {
		c->unread = errno != ENOENT && errno != ENOTDIR && errno != EACCES;
		return c;
	}
	char *buf = NULL, section[128] = "";
	size_t cap = 0;
	ssize_t len;
	while ((len = getline(&buf, &cap, f)) >= 0) {
		while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r'))
			buf[--len] = 0;
		Line l = {xstrdup(buf), NULL, NULL, NULL};
		char *s = trimmed(buf);   /* (the line itself, kept above: a long value isn't cut short) */
		if (*s == '[') {
			if (strchr(s, ']'))
				header_name(s, section, sizeof section);
		} else if (*s && *s != '#' && *s != ';') {
			char *eq = strchr(s, '=');
			if (eq) {
				*eq = 0;
				l.section = xstrdup(section);
				l.key = xstrdup(trimmed(s));
				l.value = xstrdup(decode(trimmed(eq + 1)));
			}
		}
		add(c, l);
	}
	c->unread = !feof(f);
	free(buf);
	fclose(f);
	return c;
}

void config_free(Config *c)
{
	if (!c)
		return;
	for (int i = 0; i < c->n; i++) {
		free(c->lines[i].text);
		free(c->lines[i].section);
		free(c->lines[i].key);
		free(c->lines[i].value);
	}
	free(c->lines);
	free(c);
}

static Line *find(const Config *c, const char *section, const char *key)
{
	for (int i = c->n - 1; i >= 0; i--)   /* (the last one wins, as when read top to bottom) */
		if (c->lines[i].key && !strcasecmp(c->lines[i].section, section) && !strcasecmp(c->lines[i].key, key))
			return &c->lines[i];
	return NULL;
}

const char *config_get(const Config *c, const char *section, const char *key, const char *fallback)
{
	const Line *l = find(c, section, key);
	return l ? l->value : fallback;
}

int config_bool(const Config *c, const char *section, const char *key, int fallback)
{
	const char *v = config_get(c, section, key, NULL);
	if (!v)
		return fallback;
	if (!strcasecmp(v, "true") || !strcasecmp(v, "yes") || !strcasecmp(v, "on") || !strcmp(v, "1"))
		return 1;
	if (!strcasecmp(v, "false") || !strcasecmp(v, "no") || !strcasecmp(v, "off") || !strcmp(v, "0"))
		return 0;
	return fallback;
}

int config_int(const Config *c, const char *section, const char *key, int fallback)
{
	const char *v = config_get(c, section, key, NULL);
	if (!v || !*v)
		return fallback;
	char *end;
	long n = strtol(v, &end, 10);
	return *trimmed(end) ? fallback : (int)n;
}

void config_set(Config *c, const char *section, const char *key, const char *value)
{
	/* (a section or key that wouldn't read back as itself isn't written at all) */
	for (const char *s = section; *s; s++)
		if ((unsigned char)*s < 0x20 || *s == 0x7f || *s == ']')
			return;
	for (const char *s = key; *s; s++)
		if ((unsigned char)*s < 0x20 || *s == 0x7f || *s == '=')
			return;
	if (!*key || strchr("[#;", *key) || isspace((unsigned char)*key))
		return;
	char *enc = config_escaped(value), *text = malloc(strlen(key) + strlen(enc) + 4);
	if (!text) {
		perror("deskpad");
		exit(1);
	}
	sprintf(text, "%s = %s", key, enc);
	free(enc);
	Line *l = find(c, section, key);
	if (l) {   /* in place: its neighbours and comments stay where they are */
		free(l->text);
		free(l->value);
		l->text = text;
		l->value = xstrdup(value);
		return;
	}
	/* new: after the section's last line, or a new section at the end */
	int at = -1;
	char cur[128] = "";
	for (int i = 0; i < c->n; i++) {
		const char *t = c->lines[i].text;
		while (isspace((unsigned char)*t))
			t++;
		if (*t == '[' && strchr(t, ']'))   /* (named as config_load names it, spaces trimmed) */
			header_name(t, cur, sizeof cur);
		if (!strcasecmp(cur, section) && (*t || c->lines[i].key))   /* (not the blank line before the next one) */
			at = i;
	}
	Line nl = {text, xstrdup(section), xstrdup(key), xstrdup(value)};
	if (at < 0) {
		char head[160];
		if (c->n && c->lines[c->n - 1].text[0])
			add(c, (Line){xstrdup(""), NULL, NULL, NULL});
		snprintf(head, sizeof head, "[%s]", section);
		add(c, (Line){xstrdup(head), NULL, NULL, NULL});
		add(c, nl);
		return;
	}
	add(c, (Line){0});   /* (room for one more) */
	memmove(c->lines + at + 2, c->lines + at + 1, (size_t)(c->n - 1 - (at + 1)) * sizeof *c->lines);
	c->lines[at + 1] = nl;
}

void config_set_bool(Config *c, const char *section, const char *key, int value)
{
	config_set(c, section, key, value ? "true" : "false");
}

void config_set_int(Config *c, const char *section, const char *key, int value)
{
	char v[32];
	snprintf(v, sizeof v, "%d", value);
	config_set(c, section, key, v);
}

static int make_dirs(const char *path, unsigned above, int last, unsigned mode)
{
	char p[PATH_MAX];
	int why = 0;
	if (snprintf(p, sizeof p, "%s", path) >= (int)sizeof p) {
		errno = ENAMETOOLONG;
		return -1;
	}
	for (char *s = p + 1; *p && *s; s++)
		if (*s == '/') {
			*s = 0;
			if (mkdir(p, (mode_t)above) != 0 && errno != EEXIST && !why)
				why = errno;
			*s = '/';
		}
	if (!last || mkdir(p, (mode_t)mode) == 0 || errno == EEXIST)
		return 0;
	if (errno == ENOENT && why)   /* (the reason's the one above that couldn't be made) */
		errno = why;
	return -1;
}

int config_make_dirs(const char *path, unsigned above, unsigned mode) { return make_dirs(path, above, 1, mode); }

void config_make_dirs_for(const char *file, unsigned mode) { make_dirs(file, mode, 0, mode); }

int save_open(Saving *s, const char *path)
{
	config_make_dirs_for(path, 0755);
	/* (a link: what it points at is written, unless that's somewhere that can't be. The process's number: two
	   programs saving at once don't write into the same one) */
	for (int link = realpath(path, s->path) != NULL; ; link = 0) {
		if (!link)
			snprintf(s->path, sizeof s->path, "%s", path);
		snprintf(s->tmp, sizeof s->tmp, "%s.%d.new", s->path, (int)getpid());
		if ((s->f = fopen(s->tmp, "we")) || !link)
			break;
	}
	struct stat st;
	if (s->f && stat(s->path, &st) == 0)
		(void)!fchmod(fileno(s->f), st.st_mode & 0777);
	return s->f ? 0 : -1;
}

int save_close(Saving *s)
{
	int bad = ferror(s->f);
	if (fclose(s->f) != 0 || bad || rename(s->tmp, s->path) != 0) {
		int why = errno;
		remove(s->tmp);
		errno = why;
		return -1;
	}
	return 0;
}

int save_text(const char *path, const char *s, size_t n)
{
	Saving to;
	if (save_open(&to, path) != 0)
		return -1;
	fwrite(s, 1, n, to.f);
	return save_close(&to);
}

int config_save(const Config *c, const char *path)
{
	Saving s;
	if (c->unread || save_open(&s, path) != 0)
		return -1;
	for (int i = 0; i < c->n; i++)
		fprintf(s.f, "%s\n", c->lines[i].text);
	return save_close(&s);
}

int config_save_lines(const char *path, char *const *lines, int n)
{
	Saving s;
	if (save_open(&s, path) != 0)
		return -1;
	for (int i = 0; i < n; i++)
		if (!strpbrk(lines[i], "\r\n"))   /* (one per line: one with a line break in it would come back as two) */
			fprintf(s.f, "%s\n", lines[i]);
	return save_close(&s);
}

int config_user_dir(const char *key, const char *fallback, char *out, size_t n)
{
	const char *home = getenv("HOME");
	if (!home)
		home = "";
	snprintf(out, n, "%s/%s", home, fallback);
	char path[1024], line[1024], want[64];
	config_user_file(path, sizeof path, "user-dirs.dirs");
	snprintf(want, sizeof want, "XDG_%s_DIR=\"", key);
	size_t wl = strlen(want);
	FILE *f = fopen(path, "r");
	while (f && fgets(line, sizeof line, f)) {
		if (strncmp(line, want, wl))
			continue;
		char *v = line + wl, *e = strchr(v, '"');
		if (!e)
			continue;
		*e = 0;
		if (!strncmp(v, "$HOME", 5))
			snprintf(out, n, "%s%s", home, v + 5);
		else
			snprintf(out, n, "%s", v);
	}
	if (f)
		fclose(f);
	size_t ol = strlen(out), hl = strlen(home);
	while (ol > 1 && out[ol - 1] == '/')
		out[--ol] = 0;
	return !(ol == hl && !strncmp(out, home, hl));
}

int config_keys(const Config *c, const char *section, const char *prefix, char out[][64], int max)
{
	int n = 0;
	size_t pl = strlen(prefix);
	for (int i = 0; i < c->n && n < max; i++) {
		const Line *l = &c->lines[i];
		if (!l->key || strcasecmp(l->section, section) || strncasecmp(l->key, prefix, pl) || strlen(l->key) - pl >= 64)
			continue;
		int seen = 0;
		for (int k = 0; k < n && !seen; k++)
			seen = !strcasecmp(out[k], l->key + pl);
		if (!seen)
			snprintf(out[n++], 64, "%s", l->key + pl);
	}
	return n;
}

void config_unset(Config *c, const char *section, const char *key)
{
	for (int i = 0; i < c->n; i++) {
		Line *l = &c->lines[i];
		if (!l->key || strcasecmp(l->section, section) || strcasecmp(l->key, key))
			continue;
		free(l->text);
		free(l->section);
		free(l->key);
		free(l->value);
		memmove(c->lines + i, c->lines + i + 1, (size_t)(c->n - i - 1) * sizeof *c->lines);
		c->n--, i--;
	}
}

int config_sections(const Config *c, const char **out, int max)
{
	int n = 0;
	for (int i = 0; i < c->n && n < max; i++) {
		const char *s = c->lines[i].section;
		if (!s || !c->lines[i].key)
			continue;
		int seen = 0;
		for (int k = 0; k < n && !seen; k++)
			seen = !strcasecmp(out[k], s);
		if (!seen)
			out[n++] = s;
	}
	return n;
}

int config_in_path(const char *prog)
{
	if (strchr(prog, '/'))
		return access(prog, X_OK) == 0;
	const char *path = getenv("PATH");
	char list[4096], full[1200];
	snprintf(list, sizeof list, "%s", path && *path ? path : "/usr/local/bin:/usr/bin:/bin");
	char *save = NULL;
	for (char *d = strtok_r(list, ":", &save); d; d = strtok_r(NULL, ":", &save)) {
		snprintf(full, sizeof full, "%s/%s", d, prog);
		if (access(full, X_OK) == 0)
			return 1;
	}
	return 0;
}
