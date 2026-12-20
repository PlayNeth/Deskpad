/* The X server: see xserver.h. */
#define _GNU_SOURCE
#include "xserver.h"
#include "config.h"

#include <ctype.h>
#include <dirent.h>
#include <glob.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define OUR_FILE "30-deskpad.conf"            /* options: read late, so they win over earlier classes */
#define DRIVER_FILE "00-deskpad-driver.conf"  /* the driver: X uses the first Device section it reads */
#define XC_FILE "30-xcontrol.conf"            /* XControl's two, as Deskpad's: Deskpad's Advanced came from it */
#define XC_DRIVER_FILE "00-xcontrol-driver.conf"

static const char *env_or(const char *name, const char *fallback)
{
	const char *v = getenv(name);
	return v && *v ? v : fallback;
}

const char *xconf_dir(void)
{
	return env_or("DESKPAD_XORG_DIR", "/etc/X11/xorg.conf.d");
}

/* ---------- the log ---------- */

/* the display's number, from $DISPLAY (":0", ":0.0", "localhost:10") */
static int display_number(void)
{
	const char *d = getenv("DISPLAY"), *c = d ? strrchr(d, ':') : NULL;
	return c && isdigit((unsigned char)c[1]) ? atoi(c + 1) : -1;
}

/* the newest X*.N.log: a rootless server logs under your home (XLibre from 25.2 in ~/.local/state, X.Org and
   older XLibre in ~/.local/share), a root one in /var/log (one a display manager starts, which XLibre leaves for
   root alone to read); 0 found, -2 found but not readable (out names it), -1 none */
static int find_log(char *out, size_t n)
{
	const char *env = getenv("DESKPAD_XLOG");
	if (env && *env) {
		snprintf(out, n, "%s", env);
		return access(out, R_OK) == 0 ? 0 : -1;
	}
	int num = display_number();
	if (num < 0)
		return -1;
	const char *home = env_or("HOME", "/"), *state = getenv("XDG_STATE_HOME"), *data = getenv("XDG_DATA_HOME");
	char dirs[4][PATH_MAX];
	if (state && *state)
		snprintf(dirs[0], sizeof dirs[0], "%s/xorg", state), snprintf(dirs[1], sizeof dirs[1], "%s/xlibre", state);
	else
		snprintf(dirs[0], sizeof dirs[0], "%s/.local/state/xorg", home),
		snprintf(dirs[1], sizeof dirs[1], "%s/.local/state/xlibre", home);
	if (data && *data)
		snprintf(dirs[2], sizeof dirs[2], "%s/xorg", data);
	else
		snprintf(dirs[2], sizeof dirs[2], "%s/.local/share/xorg", home);
	snprintf(dirs[3], sizeof dirs[3], "/var/log");
	time_t best = 0;
	int found = -1;
	for (int i = 0; i < 4; i++) {
		char pat[PATH_MAX + 32];
		glob_t g;
		snprintf(pat, sizeof pat, "%.4000s/X*.%d.log", dirs[i], num);
		if (glob(pat, 0, NULL, &g) != 0)
			continue;
		for (size_t k = 0; k < g.gl_pathc; k++) {
			struct stat st;
			if (stat(g.gl_pathv[k], &st) == 0 && (found == -1 || st.st_mtime > best)) {
				best = st.st_mtime;   /* (an older one of yours is an earlier session's: never the one in use) */
				snprintf(out, n, "%s", g.gl_pathv[k]);
				found = access(g.gl_pathv[k], R_OK) == 0 ? 0 : -2;
			}
		}
		globfree(&g);
	}
	return found;
}

static XModule *module(XLog *log, const char *name)
{
	for (int i = 0; i < log->nmods; i++)
		if (!strcmp(log->mods[i].name, name))
			return &log->mods[i];
	if (log->nmods == XLOG_MODULES)
		return NULL;
	XModule *m = &log->mods[log->nmods++];
	memset(m, 0, sizeof *m);
	snprintf(m->name, sizeof m->name, "%s", name);
	m->kind = XM_OTHER;
	return m;
}

/* "Option "Name" "value"" at s: the name and value (value may be missing); 1 when it is one */
static int parse_option(const char *s, char *name, size_t nn, char *value, size_t vn)
{
	if (strncmp(s, "Option \"", 8))
		return 0;
	s += 8;
	const char *e = strchr(s, '"');
	if (!e)
		return 0;
	snprintf(name, nn, "%.*s", (int)(e - s), s);
	value[0] = 0;
	if (e[1] == ' ' && e[2] == '"') {
		const char *v = e + 3, *ve = strchr(v, '"');
		if (ve)
			snprintf(value, vn, "%.*s", (int)(ve - v), v);
	}
	return 1;
}

static void add_used(XLog *log, const char *scope, const char *name, const char *value, int config)
{
	for (int i = 0; i < log->nused; i++)
		if (!strcmp(log->used[i].scope, scope) && !strcasecmp(log->used[i].name, name)) {
			snprintf(log->used[i].value, sizeof log->used[i].value, "%s", value);
			log->used[i].config = config;
			return;
		}
	if (log->nused == XLOG_USED)
		return;
	XUsed *u = &log->used[log->nused++];
	snprintf(u->scope, sizeof u->scope, "%s", scope);
	snprintf(u->name, sizeof u->name, "%s", name);
	snprintf(u->value, sizeof u->value, "%s", value);
	u->config = config;
}

void xlog_parse(const char *text, XLog *log)
{
	XModule *cur = NULL;
	char loading[48] = "";
	int modules_started = 0;
	const char *dev = strstr(text, "|-->Device \"");
	if (dev) {
		dev += 12;
		const char *e = strchr(dev, '"');
		if (e)
			snprintf(log->device, sizeof log->device, "%.*s", (int)(e - dev), dev);
	}
	for (const char *p = text; *p;) {
		const char *nl = strchr(p, '\n');
		size_t len = nl ? (size_t)(nl - p) : strlen(p);
		char raw[1024];
		snprintf(raw, sizeof raw, "%.*s", (int)(len < sizeof raw ? len : sizeof raw - 1), p);
		p += len + (nl != NULL);
		size_t rl = strlen(raw);
		while (rl && (raw[rl - 1] == '\r' || raw[rl - 1] == ' '))
			raw[--rl] = 0;
		/* the time stamp: "[    22.541] " (X.Org) or "[2026-10-20 20:48:19] " (XLibre) */
		char *line = raw;
		if (*line == '[') {
			char *e = strchr(line, ']');
			int stamp = e != NULL;
			for (char *c = line + 1; stamp && c < e; c++)
				stamp = isdigit((unsigned char)*c) || *c == ' ' || *c == '.' || *c == ':' || *c == '-';
			if (stamp)
				line = e + 1 + (e[1] == ' ');
		}
		char *t;
		if (!*log->server && ((t = strstr(line, "X.Org X Server ")) || (t = strstr(line, "XLibre X Server ")))) {
			int xorg = t[0] == 'X' && t[1] == '.';
			snprintf(log->server, sizeof log->server, "%s", xorg ? "X.Org" : "XLibre");
			sscanf(t + (xorg ? 15 : 16), "%31[0-9.]", log->version);
			continue;
		}
		char a[256], b[256];
		if (sscanf(line, "(II) LoadModule: \"%47[^\"]\"", a) == 1) {
			modules_started = 1;
			snprintf(loading, sizeof loading, "%.47s", a);
			XModule *m = module(log, a);
			if (m)
				m->unloaded = 0;
			cur = NULL;
			continue;
		}
		if (sscanf(line, "(II) Loading %255s", a) == 1 && strstr(a, ".so") && !strchr(line + 13, ' ')) {
			char name[48];
			if (*loading)
				snprintf(name, sizeof name, "%s", loading);
			else {   /* (libfoo.so, foo_drv.so: the module's name) */
				const char *base = strrchr(a, '/');
				base = base ? base + 1 : a;
				if (!strncmp(base, "lib", 3))
					base += 3;
				snprintf(name, sizeof name, "%.47s", base);
				char *x = strstr(name, "_drv.so");
				if (!x)
					x = strstr(name, ".so");
				if (x)
					*x = 0;
			}
			XModule *m = module(log, name);
			if (m)
				snprintf(m->path, sizeof m->path, "%s", a);
			loading[0] = 0;
			cur = NULL;
			continue;
		}
		if (sscanf(line, "(II) Module %47[^:]: vendor=", a) == 1) {
			cur = module(log, a);
			continue;
		}
		if (cur && *line == '\t') {   /* (the module's details, indented) */
			char *s = line;
			while (*s == ' ' || *s == '\t')
				s++;
			char *v = strstr(s, "module version = ");
			if (v)
				sscanf(v + 17, "%31s", cur->version);
			if (sscanf(s, "ABI class: %63[^,], version %15[0-9.]", a, b) == 2) {
				snprintf(cur->abi, sizeof cur->abi, "%.63s", a);
				snprintf(cur->abi_version, sizeof cur->abi_version, "%.15s", b);
			}
			continue;
		}
		cur = NULL;
		if (sscanf(line, "(II) UnloadModule: \"%47[^\"]\"", a) == 1) {
			for (int i = 0; i < log->nmods; i++)
				if (!strcmp(log->mods[i].name, a))
					log->mods[i].unloaded = 1;
			continue;
		}
		/* "(**) AMDGPU(0): Option "TearFree" "on"": a driver's, for its screen */
		char tag[4], prefix[48], screen[8];
		int used = 0;
		if (sscanf(line, "(%3[^)]) %47[A-Za-z0-9_](%7[G0-9]): %n", tag, prefix, screen, &used) == 3 && used) {
			char drv[48];
			snprintf(drv, sizeof drv, "%s", !strcmp(prefix, "modeset") ? "modesetting" : prefix);
			for (char *c = drv; *c; c++)
				*c = (char)tolower((unsigned char)*c);
			const char *rest = line + used;
			XModule *m = NULL;
			for (int i = 0; i < log->nmods; i++)
				if (!strcmp(log->mods[i].name, drv))
					m = &log->mods[i];
			if (m) {
				int seen = 0;
				for (int i = 0; i < m->nscreens; i++)
					seen |= !strcmp(m->screens[i], screen);
				if (!seen && m->nscreens < 8)
					snprintf(m->screens[m->nscreens++], 8, "%s", screen);
			}
			char name[64], value[128];
			if ((!strcmp(tag, "**") || !strcmp(tag, "==")) && parse_option(rest, name, sizeof name, value, sizeof value))
				add_used(log, drv, name, value, tag[0] == '*');
			if (!strcmp(tag, "WW") && parse_option(rest, name, sizeof name, value, sizeof value) &&
			    strstr(rest, "is not used") && log->nunused < 32) {
				snprintf(log->unused[log->nunused][0], 64, "%s", drv);
				snprintf(log->unused[log->nunused++][1], 64, "%s", name);
			}
			const char *card = strstr(rest, "/dev/dri/card");
			if (card && m) {
				char c[24];
				snprintf(c, sizeof c, "%.*s", (int)strspn(card, "/devricard0123456789"), card);
				int seen = 0;
				for (int i = 0; i < m->ncards; i++)
					seen |= !strcmp(m->cards[i], c);
				if (!seen && m->ncards < 4)
					snprintf(m->cards[m->ncards++], 24, "%s", c);
			}
			continue;
		}
		/* "(**) Option "DontZap" "false"": the server's own, before the modules */
		if (!modules_started && (!strncmp(line, "(**) ", 5) || !strncmp(line, "(==) ", 5))) {
			char name[64], value[128];
			if (parse_option(line + 5, name, sizeof name, value, sizeof value))
				add_used(log, "server", name, value, line[1] == '*');
		}
	}
	for (int i = 0; i < log->nmods; i++) {
		XModule *m = &log->mods[i];
		char abi[64];
		snprintf(abi, sizeof abi, "%s", m->abi);
		for (char *c = abi; *c; c++)
			*c = (char)tolower((unsigned char)*c);
		m->kind = strstr(abi, "video driver") || strstr(m->path, "/drivers/") ? XM_VIDEO :
		          strstr(abi, "xinput") || strstr(m->path, "/input/") ? XM_INPUT :
		          strstr(abi, "extension") || strstr(m->path, "/extensions/") ? XM_EXTENSION : XM_OTHER;
	}
}

int xlog_read(XLog *log)
{
	memset(log, 0, sizeof *log);
	int r = find_log(log->path, sizeof log->path);
	if (r != 0)
		return r;
	char *text = config_read_text(log->path, 64u << 20);
	if (!text)
		return -2;
	xlog_parse(text, log);
	free(text);
	return 0;
}

int xlog_video_in_use(const XLog *log, const XModule **out, int max)
{
	int n = 0;
	for (int i = 0; i < log->nmods && n < max; i++)
		if (log->mods[i].kind == XM_VIDEO && !log->mods[i].unloaded && log->mods[i].nscreens)
			out[n++] = &log->mods[i];
	return n;
}

const XUsed *xlog_used(const XLog *log, const char *scope, const char *name)
{
	for (int i = 0; i < log->nused; i++)
		if (!strcmp(log->used[i].scope, scope) && !strcasecmp(log->used[i].name, name))
			return &log->used[i];
	return NULL;
}

/* ---------- the manuals ---------- */

static char *read_man(const char *name, int section)
{
	const char *dirs = env_or("DESKPAD_MANDIRS", "/usr/share/man:/usr/local/share/man");
	char list[1024];
	snprintf(list, sizeof list, "%s", dirs);
	for (char *save = NULL, *d = strtok_r(list, ":", &save); d; d = strtok_r(NULL, ":", &save)) {
		char pat[PATH_MAX];
		glob_t g;
		snprintf(pat, sizeof pat, "%s/man%d/%s.%d*", d, section, name, section);
		if (glob(pat, 0, NULL, &g) != 0)
			continue;
		char path[PATH_MAX];
		snprintf(path, sizeof path, "%s", g.gl_pathv[0]);
		globfree(&g);
		const char *z = strrchr(path, '.');
		const char *tool = !strcmp(z, ".gz") ? "gzip" : !strcmp(z, ".xz") || !strcmp(z, ".lzma") ? "xz" :
		                   !strcmp(z, ".zst") ? "zstd" : !strcmp(z, ".bz2") ? "bzip2" : NULL;
		if (!tool)
			return config_read_text(path, 4u << 20);
		/* (decompressed by its tool; the path is a file glob found, quoted for the shell) */
		char cmd[PATH_MAX + 128], q[PATH_MAX * 2];
		size_t k = 0;
		for (const char *c = path; *c && k < sizeof q - 5; c++) {
			if (*c == '\'') {
				memcpy(q + k, "'\\''", 4);
				k += 4;
			} else
				q[k++] = *c;
		}
		q[k] = 0;
		snprintf(cmd, sizeof cmd, "%s -dc '%.4096s' 2>/dev/null", tool, q);
		FILE *f = popen(cmd, "r");
		if (!f)
			return NULL;
		size_t cap = 65536, n = 0, got;
		char *buf = malloc(cap + 1);
		while (buf && (got = fread(buf + n, 1, cap - n, f)) > 0) {
			n += got;
			if (n == cap && cap < (8u << 20)) {
				char *nb = realloc(buf, cap * 2 + 1);
				if (!nb)
					break;
				buf = nb, cap *= 2;
			} else if (n == cap)
				break;
		}
		pclose(f);
		if (buf)
			buf[n] = 0;
		return buf;
	}
	return NULL;
}

/* roff to plain text, roughly: enough for an option's description */
static char *plain(char **lines, int n)
{
	size_t cap = 1024, k = 0;
	char *out = malloc(cap);
	if (!out)
		return NULL;
	out[0] = 0;
#define ADD(s, len) do { size_t l_ = (len); while (k + l_ + 2 > cap) { char *nb = realloc(out, cap *= 2); if (!nb) return out; out = nb; } memcpy(out + k, s, l_); k += l_; out[k] = 0; } while (0)
	for (int i = 0; i < n; i++) {
		char *ln = lines[i];
		if (!strncmp(ln, ".br", 3) || !strncmp(ln, ".PP", 3) || !strncmp(ln, ".sp", 3) || !strcmp(ln, ".P") ||
		    !strncmp(ln, ".LP", 3)) {
			ADD("\n", 1);
			continue;
		}
		if (!strncmp(ln, ".\\\"", 3) || !strncmp(ln, "'\\\"", 3))
			continue;
		char buf[1024];
		if (ln[0] == '.') {   /* (.B, .I, .BR...: the words; others: skipped) */
			char macro[4];
			int used = 0;
			if (sscanf(ln, ".%3[A-Z]%n", macro, &used) != 1 || (ln[used] != ' ' && ln[used] != '\t'))
				continue;
			int two = strlen(macro) == 2 && strchr("BIRS", macro[0]) && strchr("BIRM", macro[1]);
			if (strlen(macro) > 2 || (strlen(macro) == 2 && !two) || (strlen(macro) == 1 && !strchr("BI", macro[0])))
				continue;
			size_t o = 0;
			for (char *c = ln + used; *c && o < sizeof buf - 2;) {
				while (*c == ' ' || *c == '\t')
					c++;
				if (!*c)
					break;
				if (*c == '"') {
					char *e = strchr(c + 1, '"');
					size_t l = e ? (size_t)(e - c - 1) : strlen(c + 1);
					if (o + l >= sizeof buf - 2)
						break;
					memcpy(buf + o, c + 1, l);
					o += l;
					c = e ? e + 1 : c + 1 + l;
				} else {
					while (*c && *c != ' ' && *c != '\t' && o < sizeof buf - 2)
						buf[o++] = *c++;
				}
				if (!two && o < sizeof buf - 2)
					buf[o++] = ' ';
			}
			buf[o] = 0;
			ln = buf;
		}
		ADD(ln, strlen(ln));
		ADD(" ", 1);
	}
#undef ADD
	/* roff's escapes */
	static const struct { const char *from, *to; } esc[] = {
	    {"\\*q", "\""}, {"\\-", "-"}, {"\\(em", "—"}, {"\\(en", "–"}, {"\\&", ""}, {"\\^", ""}, {"\\|", ""},
	    {"\\e", "\\"}, {"\\ ", " "}, {"\\fB", ""}, {"\\fI", ""}, {"\\fR", ""}, {"\\fP", ""}};
	char *r = out, *w = out;
	while (*r) {
		size_t i;
		for (i = 0; i < sizeof esc / sizeof *esc; i++)
			if (!strncmp(r, esc[i].from, strlen(esc[i].from)))
				break;
		if (i < sizeof esc / sizeof *esc) {
			size_t fl = strlen(esc[i].from), tl = strlen(esc[i].to);
			memmove(w, esc[i].to, tl);   /* (never longer than what it replaces) */
			w += tl, r += fl;
		} else if (r[0] == '\\' && r[1] == 'f' && r[2] == '(' && r[3] && r[4])
			r += 5;
		else if (r[0] == '\\' && r[1] == 's' && (isdigit((unsigned char)r[2]) || r[2] == '+' || r[2] == '-'))
			r += 3 + (r[2] == '+' || r[2] == '-');
		else
			*w++ = *r++;
	}
	*w = 0;
	/* spaces squeezed, and each paragraph trimmed */
	r = w = out;
	int sp = 0, start = 1;
	for (; *r; r++) {
		if (*r == ' ' || *r == '\t') {
			sp = 1;
			continue;
		}
		if (*r == '\n') {
			while (w > out && w[-1] == ' ')
				w--;
			if (w > out && w[-1] != '\n')
				*w++ = '\n';
			sp = 0, start = 1;
			continue;
		}
		if (sp && !start)
			*w++ = ' ';
		sp = start = 0;
		*w++ = *r;
	}
	while (w > out && (w[-1] == ' ' || w[-1] == '\n'))
		w--;
	*w = 0;
	return out;
}

int xoptions_read(const char *man, int section, const char *heading, XOption **out)
{
	*out = NULL;
	char *text = read_man(man, section);
	if (!text)
		return 0;
	/* the lines, from the heading's section only when asked */
	int cap = 1024, n = 0;
	char **lines = malloc(sizeof *lines * (size_t)cap);
	for (char *save = NULL, *l = strtok_r(text, "\n", &save); lines && l; l = strtok_r(NULL, "\n", &save)) {
		if (n == cap) {
			char **nl = realloc(lines, sizeof *lines * (size_t)(cap *= 2));
			if (!nl)
				break;
			lines = nl;
		}
		lines[n++] = l;
	}
	int from = 0, to = n;
	if (heading) {
		from = -1;
		for (int i = 0; i < n && from < 0; i++)
			if (!strncmp(lines[i], ".SH", 3) && strcasestr(lines[i], heading))
				from = i + 1;
		if (from < 0)
			from = to = 0;
		for (int i = from; i < n; i++)
			if (!strncmp(lines[i], ".SH", 3)) {
				to = i;
				break;
			}
	}
	int nopt = 0, ocap = 32, cur = -1, dstart = 0;
	XOption *o = malloc(sizeof *o * (size_t)ocap);
	for (int i = from; o && i <= to; i++) {
		const char *l = i < to ? lines[i] : ".TP";
		/* .BI "Option \*qTearFree\*q \*q" boolean \*q */
		char name[64] = "", type[32] = "";
		int is_opt = sscanf(l, ".BI \"Option \\*q%63[A-Za-z0-9_]\\*q", name) == 1;
		if (is_opt) {
			const char *q = strstr(l + 4, "\\*q\"");   /* (after the name: the type's quote) */
			if (q) {
				q += 4;
				while (*q == ' ')
					q++;
				snprintf(type, sizeof type, "%.*s", (int)strcspn(q, " \\\""), q);
				for (char *c = type; *c; c++)
					if (*c == '\\')
						*c = 0;
			}
		}
		if (is_opt || !strncmp(l, ".TP", 3) || !strncmp(l, ".SH", 3) || !strncmp(l, ".SS", 3) || !strncmp(l, ".IP", 3)) {
			if (cur >= 0) {
				o[cur].desc = plain(lines + dstart, i - dstart);
				int dup = 0;
				for (int k = 0; k < cur; k++)
					dup |= !strcasecmp(o[k].name, o[cur].name);
				if (dup) {
					free(o[cur].desc);
					nopt--;
				}
				cur = -1;
			}
			if (is_opt) {
				if (nopt == ocap) {
					XOption *no = realloc(o, sizeof *o * (size_t)(ocap *= 2));
					if (!no)
						break;
					o = no;
				}
				cur = nopt++;
				memset(&o[cur], 0, sizeof o[cur]);
				snprintf(o[cur].name, sizeof o[cur].name, "%s", name);
				snprintf(o[cur].type, sizeof o[cur].type, "%s", type);
				dstart = i + 1;
			}
		}
	}
	free(lines);
	free(text);
	*out = o;
	return o ? nopt : 0;
}

void xoptions_free(XOption *o, int n)
{
	for (int i = 0; i < n; i++)
		free(o[i].desc);
	free(o);
}

/* ---------- GPUs and drivers ---------- */

int xgpus(XGpu *out, int max)
{
	const char *sys = env_or("DESKPAD_SYSROOT", "/sys");
	char pat[PATH_MAX];
	glob_t g;
	snprintf(pat, sizeof pat, "%s/class/drm/card[0-9]*", sys);
	int n = 0;
	if (glob(pat, 0, NULL, &g) != 0)
		return 0;
	for (size_t i = 0; i < g.gl_pathc && n < max; i++) {
		const char *base = strrchr(g.gl_pathv[i], '/') + 1;
		if (strchr(base, '-'))
			continue;   /* (card1-DP-1: a connector) */
		char p[PATH_MAX], real[PATH_MAX];
		snprintf(p, sizeof p, "%s/device/driver", g.gl_pathv[i]);
		if (!realpath(p, real))
			continue;
		const char *kd = strrchr(real, '/') + 1;
		if (!strcmp(kd, "simpledrm") || !strcmp(kd, "efifb") || !strcmp(kd, "vgem") || !strcmp(kd, "vkms"))
			continue;   /* (firmware framebuffers) */
		XGpu *x = &out[n++];
		memset(x, 0, sizeof *x);
		snprintf(x->card, sizeof x->card, "/dev/dri/%.12s", base);
		snprintf(x->kdriver, sizeof x->kdriver, "%.31s", kd);
		snprintf(p, sizeof p, "%s/device", g.gl_pathv[i]);
		unsigned dom, bus, slot, fn;
		if (realpath(p, real) && sscanf(strrchr(real, '/') + 1, "%4x:%2x:%2x.%1x", &dom, &bus, &slot, &fn) == 4) {
			if (dom)
				snprintf(x->busid, sizeof x->busid, "PCI:%u@%u:%u:%u", bus, dom, slot, fn);
			else
				snprintf(x->busid, sizeof x->busid, "PCI:%u:%u:%u", bus, slot, fn);
		}
	}
	globfree(&g);
	if (n == 1)
		out[0].busid[0] = 0;   /* (one GPU: no BusID; XLibre 25 has been seen crashing in its bus probe with one) */
	return n;
}

/* the ABI a module was built for, from its XF86ModuleVersionInfo (found by the marker the server puts there):
   major << 16 | minor, or -1 */
static long module_abi(const char *path)
{
	static const unsigned char marker[8] = {0xc5, 0xfd, 0x23, 0xef, 0x3a, 0x02, 0xdc, 0x10};
	FILE *f = fopen(path, "rb");
	if (!f)
		return -1;
	unsigned char buf[65536 + 32];
	size_t keep = 0, got;
	long abi = -1;
	while (abi < 0 && (got = fread(buf + keep, 1, 65536, f)) > 0) {
		size_t n = keep + got;
		for (size_t i = 0; i + 28 <= n; i++)
			if (!memcmp(buf + i, marker, 8)) {
				abi = (long)((unsigned)buf[i + 24] | (unsigned)buf[i + 25] << 8 | (unsigned)buf[i + 26] << 16 |
				             (unsigned)buf[i + 27] << 24);
				break;
			}
		keep = n < 32 ? n : 32;   /* (a marker split between two reads) */
		memmove(buf, buf + n - keep, keep);
	}
	fclose(f);
	return abi;
}

int xdrivers_installed(const XLog *log, char out[][32], int max)
{
	/* where the running server looks: its own module folder (XLibre: its ABI folder first) */
	const char *roots = env_or("DESKPAD_XMODULES", "/usr/lib/xorg/modules:/usr/lib64/xorg/modules:/usr/local/lib/xorg/modules");
	char base[PATH_MAX] = "", tag[64] = "";
	for (int i = 0; log && i < log->nmods && !*base; i++) {
		const char *d = strstr(log->mods[i].path, "/modules/");
		if (d && strstr(log->mods[i].path, "/drivers/")) {
			snprintf(base, sizeof base, "%.*s", (int)(d - log->mods[i].path + 8), log->mods[i].path);
			if (!strncmp(d + 9, "xlibre-", 7))
				snprintf(tag, sizeof tag, "%.*s", (int)strcspn(d + 9, "/"), d + 9);
		}
	}
	if (!*base) {
		char list[1024];
		snprintf(list, sizeof list, "%s", roots);
		for (char *save = NULL, *r = strtok_r(list, ":", &save); r && !*base; r = strtok_r(NULL, ":", &save)) {
			struct stat st;
			if (stat(r, &st) == 0 && S_ISDIR(st.st_mode))
				snprintf(base, sizeof base, "%s", r);
		}
	}
	if (!*base)
		return 0;
	char dirs[8][PATH_MAX];
	int nd = 0;
	if (*tag)
		snprintf(dirs[nd++], PATH_MAX, "%s/%s", base, tag);
	if (*tag || !log || !strcmp(log->server, "XLibre")) {   /* (no log: XLibre's folders, where there are any) */
		char pat[PATH_MAX + 16];
		glob_t g;
		snprintf(pat, sizeof pat, "%s/xlibre-*", base);
		if (glob(pat, 0, NULL, &g) == 0) {
			for (size_t i = g.gl_pathc; i-- > 0 && nd < 7;) {
				int seen = 0;
				for (int k = 0; k < nd; k++)
					seen |= !strcmp(dirs[k], g.gl_pathv[i]);
				if (!seen)
					snprintf(dirs[nd++], PATH_MAX, "%s", g.gl_pathv[i]);
			}
			globfree(&g);
		}
	}
	snprintf(dirs[nd++], PATH_MAX, "%s", base);
	/* the server's video ABI (from a video driver it loaded) */
	int server_abi = -1;
	for (int i = 0; log && i < log->nmods && server_abi < 0; i++)
		if (log->mods[i].kind == XM_VIDEO && *log->mods[i].abi_version && !log->mods[i].unloaded)
			server_abi = atoi(log->mods[i].abi_version);
	int n = 0;
	char seen[64][32];
	int ns = 0;
	for (int d = 0; d < nd; d++) {
		char pat[PATH_MAX + 32];
		glob_t g;
		snprintf(pat, sizeof pat, "%.*s/drivers/*_drv.so", PATH_MAX, dirs[d]);
		if (glob(pat, 0, NULL, &g) != 0)
			continue;
		for (size_t i = 0; i < g.gl_pathc; i++) {
			const char *b = strrchr(g.gl_pathv[i], '/') + 1;
			char name[32];
			snprintf(name, sizeof name, "%.*s", (int)(strlen(b) - 7 < 31 ? strlen(b) - 7 : 31), b);
			int dup = 0;
			for (int k = 0; k < ns; k++)
				dup |= !strcmp(seen[k], name);
			if (dup || ns == 64)
				continue;   /* (the first of each name: the one the server loads) */
			snprintf(seen[ns++], 32, "%s", name);
			long abi = module_abi(g.gl_pathv[i]);
			if (server_abi >= 0 && abi >= 0 && (abi >> 16) != server_abi)
				continue;   /* (built for another server) */
			if (n < max)
				snprintf(out[n++], 32, "%s", name);
		}
		globfree(&g);
	}
	return n;
}

static int suits(const char *xdriver, const char *kdriver)
{
	static const struct { const char *x, *k[3]; } t[] = {
	    {"amdgpu", {"amdgpu"}}, {"ati", {"radeon", "amdgpu"}}, {"radeon", {"radeon"}}, {"intel", {"i915", "xe"}},
	    {"nouveau", {"nouveau"}}, {"nvidia", {"nvidia"}}};
	if (!strcmp(xdriver, "modesetting"))
		return 1;
	for (size_t i = 0; i < sizeof t / sizeof *t; i++)
		if (!strcmp(t[i].x, xdriver))
			for (int k = 0; k < 3 && t[i].k[k]; k++)
				if (!strcmp(t[i].k[k], kdriver))
					return 1;
	return 0;
}

int xdriver_choices(const char *kdriver, char installed[][32], int ninst, char out[][32], int max)
{
	int n = 0;
	for (int i = 0; i < ninst && n < max; i++)
		if (!strcmp(installed[i], "modesetting"))
			snprintf(out[n++], 32, "%s", installed[i]);
	for (int i = 0; i < ninst && n < max; i++)
		if (strcmp(installed[i], "modesetting") && suits(installed[i], kdriver))
			snprintf(out[n++], 32, "%s", installed[i]);
	return n;
}

const char *xdriver_auto(const char *kdriver, char installed[][32], int ninst)
{
	for (int i = 0; i < ninst; i++)   /* (a vendor driver's package adds a rule for its GPUs) */
		if (strcmp(installed[i], "modesetting") && strcmp(installed[i], "ati") && suits(installed[i], kdriver))
			return installed[i];
	for (int i = 0; i < ninst; i++)
		if (!strcmp(installed[i], "ati") && suits("ati", kdriver))
			return "ati";
	return "modesetting";
}

/* ---------- Deskpad's settings ---------- */

int xname_ok(const char *s)
{
	if (!isalpha((unsigned char)*s) || strlen(s) > 47)
		return 0;
	for (; *s; s++)
		if (!isalnum((unsigned char)*s) && *s != '_')
			return 0;
	return 1;
}

int xvalue_ok(const char *s)
{
	if (strlen(s) > 128)
		return 0;
	for (; *s; s++)
		if (!isalnum((unsigned char)*s) && !strchr("_.,:+-", *s))
			return 0;
	return 1;
}

static int kdriver_ok(const char *s)
{
	if (!*s || strlen(s) > 32)
		return 0;
	for (; *s; s++)
		if (!islower((unsigned char)*s) && !isdigit((unsigned char)*s) && *s != '_' && *s != '-')
			return 0;
	return 1;
}

const char *xsettings_get(const XSettings *s, const char *key, const char *name)
{
	for (int i = 0; i < s->nopts; i++)
		if (!strcmp(s->opts[i].key, key) && !strcasecmp(s->opts[i].name, name))
			return s->opts[i].value;
	return NULL;
}

void xsettings_set(XSettings *s, const char *key, const char *name, const char *value)
{
	for (int i = 0; i < s->nopts; i++)
		if (!strcmp(s->opts[i].key, key) && !strcasecmp(s->opts[i].name, name)) {
			if (!*value)
				s->opts[i--] = s->opts[--s->nopts];
			else
				snprintf(s->opts[i].value, sizeof s->opts[i].value, "%s", value);
			return;
		}
	if (!*value || s->nopts == XS_OPTS)
		return;
	XSetting *o = &s->opts[s->nopts++];
	snprintf(o->key, sizeof o->key, "%s", key);
	snprintf(o->name, sizeof o->name, "%s", name);
	snprintf(o->value, sizeof o->value, "%s", value);
}

static const char *xsettings_pick(const XSettings *s, const char *kdriver)
{
	for (int i = 0; i < s->npicks; i++)
		if (!strcmp(s->picks[i][0], kdriver))
			return s->picks[i][1];
	return "";
}

static void xsettings_set_pick(XSettings *s, const char *kdriver, const char *xdriver)
{
	for (int i = 0; i < s->npicks; i++)
		if (!strcmp(s->picks[i][0], kdriver)) {
			if (!*xdriver)
				memcpy(s->picks[i], s->picks[--s->npicks], sizeof s->picks[0]);
			else
				snprintf(s->picks[i][1], 32, "%s", xdriver);
			return;
		}
	if (*xdriver && s->npicks < 8) {
		snprintf(s->picks[s->npicks][0], 32, "%s", kdriver);
		snprintf(s->picks[s->npicks++][1], 32, "%s", xdriver);
	}
}

/* a card's own key ("amdgpu@PCI:3:0:0"), when another card has its kernel driver; else the kernel driver's */
static void pick_key(const XGpu *gpus, int ng, int g, char *out, size_t n)
{
	int shared = 0;
	for (int i = 0; i < ng; i++)
		shared += !strcmp(gpus[i].kdriver, gpus[g].kdriver);
	if (shared > 1 && *gpus[g].busid)
		snprintf(out, n, "%s@%s", gpus[g].kdriver, gpus[g].busid);
	else
		snprintf(out, n, "%s", gpus[g].kdriver);
}

const char *xsettings_pick_gpu(const XSettings *s, const XGpu *gpus, int ng, int g)
{
	char key[64];
	pick_key(gpus, ng, g, key, sizeof key);
	const char *p = xsettings_pick(s, key);
	return *p ? p : xsettings_pick(s, gpus[g].kdriver);   /* (one for the kernel driver: every card of it) */
}

void xsettings_set_pick_gpu(XSettings *s, const XGpu *gpus, int ng, int g, const char *xdriver)
{
	char key[64];
	pick_key(gpus, ng, g, key, sizeof key);
	if (strcmp(key, gpus[g].kdriver)) {
		/* (a pick for the whole kernel driver: made one for each of its cards first, so this one alone changes) */
		char all[32];
		snprintf(all, sizeof all, "%s", xsettings_pick(s, gpus[g].kdriver));
		if (*all) {
			for (int i = 0; i < ng; i++) {
				char k[64];
				pick_key(gpus, ng, i, k, sizeof k);
				if (!strcmp(gpus[i].kdriver, gpus[g].kdriver) && !*xsettings_pick(s, k))
					xsettings_set_pick(s, k, all);
			}
			xsettings_set_pick(s, gpus[g].kdriver, "");
		}
	}
	xsettings_set_pick(s, key, xdriver);
}

/* the sections of an xorg config text: cb(kind, body) for each */
static void sections(char *text, void (*cb)(const char *kind, char *body, void *arg), void *arg)
{
	for (char *c = text; *c; c++)   /* (comments out) */
		if (*c == '#') {
			while (*c && *c != '\n')
				*c++ = ' ';
			if (!*c)
				break;   /* (one at the very end: no newline after it) */
		}
	for (char *p = text; (p = strcasestr(p, "Section"));) {
		char *q = p + 7;
		while (*q == ' ' || *q == '\t')
			q++;
		if (*q != '"') {
			p = q;
			continue;
		}
		char kind[32];
		snprintf(kind, sizeof kind, "%.*s", (int)strcspn(q + 1, "\""), q + 1);
		char *end = strcasestr(q, "EndSection");
		if (!end)
			break;
		*end = 0;
		cb(kind, q + 1 + strlen(kind) + 1, arg);
		p = end + 10;
	}
}

static int quoted(const char *body, const char *key, char *out, size_t n)
{
	for (const char *p = body; (p = strcasestr(p, key));) {
		int start = p == body || p[-1] == '\n' || p[-1] == ' ' || p[-1] == '\t';
		const char *q = p + strlen(key);
		p = q;
		if (!start || (*q != ' ' && *q != '\t'))
			continue;
		while (*q == ' ' || *q == '\t')
			q++;
		if (*q != '"')
			continue;
		snprintf(out, n, "%.*s", (int)strcspn(q + 1, "\""), q + 1);
		return 1;
	}
	return 0;
}

static void our_section(const char *kind, char *body, void *arg)
{
	XSettings *s = arg;
	char key[48] = "";
	if (!strcasecmp(kind, "OutputClass")) {
		if (!quoted(body, "MatchDriver", key, sizeof key))
			return;
	} else if (strcasecmp(kind, "ServerFlags"))
		return;
	for (char *p = body; (p = strstr(p, "Option"));) {
		char name[64], value[128];
		if (parse_option(p, name, sizeof name, value, sizeof value))
			xsettings_set(s, key, name, *value ? value : "true");
		p += 6;
	}
}

static void pick_section(const char *kind, char *body, void *arg)
{
	XSettings *s = arg;
	char id[64], drv[32], kd[32], bus[24], key[64];
	int pre = 0;
	if (!strcasecmp(kind, "Device") && quoted(body, "Identifier", id, sizeof id))
		pre = !strncmp(id, "Deskpad: ", 9) ? 9 : !strncmp(id, "XControl: ", 10) ? 10 : 0;
	if (pre && quoted(body, "Driver", drv, sizeof drv)) {
		/* ("Deskpad: amdgpu", or a card's own: "Deskpad: amdgpu (PCI:3:0:0)"; XControl's named the same way) */
		int card = sscanf(id + pre, "%31s (%23[^)])", kd, bus) == 2;
		if (card)
			snprintf(key, sizeof key, "%s@%s", kd, bus);
		else
			snprintf(key, sizeof key, "%s", id + pre);
		xsettings_set_pick(s, key, drv);
		for (char *p = body; card && (p = strstr(p, "Option")); p += 6) {   /* (a card's own options) */
			char name[64], value[128];
			if (parse_option(p, name, sizeof name, value, sizeof value))
				xsettings_set(s, key, name, *value ? value : "true");
		}
	}
}

/* one of XControl's files, if it's XControl's (its identifiers say so) */
static char *xcontrol_text(const char *name)
{
	char path[PATH_MAX];
	snprintf(path, sizeof path, "%s/%s", xconf_dir(), name);
	char *text = config_read_text(path, 1u << 20);
	if (text && !strstr(text, "XControl")) {
		free(text);
		text = NULL;
	}
	return text;
}

void xsettings_read(XSettings *s)
{
	memset(s, 0, sizeof *s);
	char path[PATH_MAX];
	snprintf(path, sizeof path, "%s/%s", xconf_dir(), OUR_FILE);
	char *text = config_read_text(path, 1u << 20);
	char *xc = xcontrol_text(XC_FILE), *xcd = xcontrol_text(XC_DRIVER_FILE);
	s->xcontrol = xc || xcd;
	if (!text && xc)   /* (Deskpad's own first; XControl's settings when there are none yet) */
		text = xc, xc = NULL;
	free(xc);
	if (text) {
		const char *x = strstr(text, "# for the X driver: ");
		if (x)
			sscanf(x + 20, "%31s", s->xdriver);
		if (!strcmp(s->xdriver, "-"))
			s->xdriver[0] = 0;
		sections(text, our_section, s);
		free(text);
	}
	snprintf(path, sizeof path, "%s/%s", xconf_dir(), DRIVER_FILE);
	if (!(text = config_read_text(path, 1u << 20)) && xcd)
		text = xcd, xcd = NULL;
	free(xcd);
	if (text) {
		sections(text, pick_section, s);
		free(text);
	}
}

typedef struct { char *file, *ident, *driver; size_t fn, in, dn; const char *path; int found; } DevFind;

static void device_section(const char *kind, char *body, void *arg)
{
	DevFind *d = arg;
	if (d->found || strcasecmp(kind, "Device"))
		return;
	d->found = 1;
	snprintf(d->file, d->fn, "%s", d->path);
	if (!quoted(body, "Identifier", d->ident, d->in))
		d->ident[0] = 0;
	if (!quoted(body, "Driver", d->driver, d->dn))
		d->driver[0] = 0;
}

int xconfig_device_elsewhere(char *file, size_t fn, char *ident, size_t in, char *driver, size_t dn)
{
	DevFind d = {file, ident, driver, fn, in, dn, NULL, 0};
	const char *pats[3] = {"/usr/share/X11/xorg.conf.d/*.conf", NULL, "/etc/X11/xorg.conf"};
	char mine[PATH_MAX];
	snprintf(mine, sizeof mine, "%s/*.conf", xconf_dir());
	pats[1] = mine;
	for (int i = 0; i < 3 && !d.found; i++) {
		glob_t g;
		if (glob(pats[i], 0, NULL, &g) != 0)
			continue;
		for (size_t k = 0; k < g.gl_pathc && !d.found; k++) {
			const char *b = strrchr(g.gl_pathv[k], '/') + 1;
			if (i == 1 && (!strcmp(b, OUR_FILE) || !strcmp(b, DRIVER_FILE)))
				continue;
			char *text = config_read_text(g.gl_pathv[k], 1u << 20);
			if (!text)
				continue;
			if (i == 1 && (!strcmp(b, XC_FILE) || !strcmp(b, XC_DRIVER_FILE)) && strstr(text, "XControl")) {
				free(text);   /* (XControl's: Deskpad's own, as it were, taken over at the next save) */
				continue;
			}
			d.path = g.gl_pathv[k];
			sections(text, device_section, &d);
			free(text);
		}
		globfree(&g);
	}
	return d.found;
}

/* XLibre before 25.1.10 crashes on an OutputClass with neither Driver, Modules nor ModulePath */
static int needs_modulepath_fix(const XLog *log)
{
	if (!log || strcmp(log->server, "XLibre"))
		return 0;
	int v[4] = {0}, n = sscanf(log->version, "%d.%d.%d.%d", &v[0], &v[1], &v[2], &v[3]);
	if (n < 2)
		return 1;   /* (unknown: the workaround is harmless) */
	if (n == 4 && v[0] == 1)   /* (XLibre logs "1.25.1.9" for 25.1.9) */
		v[0] = v[1], v[1] = v[2], v[2] = v[3];
	return v[0] < 25 || (v[0] == 25 && (v[1] < 1 || (v[1] == 1 && v[2] < 10)));
}

char **xsettings_helper_args(const XSettings *s, const XLog *log, const char *helper)
{
	static char store[160][192];
	static char *argv[164];
	int n = 0;
	argv[n++] = "pkexec";
	argv[n++] = (char *)helper;
	argv[n++] = "write";
	if (*s->xdriver && !kdriver_ok(s->xdriver))
		return NULL;
	snprintf(store[0], sizeof store[0], "%s", *s->xdriver ? s->xdriver : "-");
	argv[n++] = store[0];
	int k = 1;
	if (needs_modulepath_fix(log))
		argv[n++] = "fix:modulepath";
	XGpu gpus[8];
	int ng = xgpus(gpus, 8);
	/* each card's Device section: a kernel driver's pick on its card ("pick:"), or, when cards share the kernel
	   driver, on each of them ("card:", with its BusID: X takes the section whose BusID is the card's) */
	for (int g = 0; g < ng && k < 159; g++) {
		char key[64];
		pick_key(gpus, ng, g, key, sizeof key);
		const char *x = xsettings_pick_gpu(s, gpus, ng, g);
		if (!*x)
			continue;
		if (!kdriver_ok(gpus[g].kdriver) || !kdriver_ok(x))
			return NULL;
		int dup = 0;   /* (a kernel driver's pick: once, whichever of its cards) */
		for (int i = 0; i < g; i++)
			dup |= !strcmp(gpus[i].kdriver, gpus[g].kdriver) && !strcmp(key, gpus[g].kdriver);
		if (dup)
			continue;
		if (strcmp(key, gpus[g].kdriver))
			snprintf(store[k], sizeof store[k], "card:%s:%s:%s", gpus[g].kdriver, x, gpus[g].busid);
		else
			snprintf(store[k], sizeof store[k], "pick:%s:%s:%s", gpus[g].kdriver, x, *gpus[g].busid ? gpus[g].busid : "-");
		argv[n++] = store[k++];
	}
	/* (picks for a card that isn't in the computer now, an external one say: kept as they were) */
	for (int i = 0; i < s->npicks && k < 159; i++) {
		char kd[32], bus[24] = "";
		const char *at = strchr(s->picks[i][0], '@');
		snprintf(kd, sizeof kd, "%.*s", at ? (int)(at - s->picks[i][0]) : 31, s->picks[i][0]);
		if (at)
			snprintf(bus, sizeof bus, "%.23s", at + 1);
		int here = 0;
		for (int g = 0; g < ng; g++) {
			char key[64];
			pick_key(gpus, ng, g, key, sizeof key);
			here |= !strcmp(gpus[g].kdriver, kd) && (!at || !strcmp(key, s->picks[i][0]));
		}
		if (here)
			continue;
		if (!kdriver_ok(kd) || !kdriver_ok(s->picks[i][1]) || (at && strncmp(bus, "PCI:", 4)))
			return NULL;
		snprintf(store[k], sizeof store[k], "%s:%s:%s:%s", at ? "card" : "pick", kd, s->picks[i][1], at ? bus : "-");
		argv[n++] = store[k++];
	}
	for (int i = 0; i < s->nopts && k < 159; i++) {
		const XSetting *o = &s->opts[i];
		const char *at = strchr(o->key, '@');
		char kd[32] = "";
		snprintf(kd, sizeof kd, "%.*s", at ? (int)(at - o->key) : 31, o->key);
		if (!xname_ok(o->name) || !xvalue_ok(o->value) || (*o->key && !kdriver_ok(kd)) ||
		    (at && strncmp(at + 1, "PCI:", 4)))
			return NULL;
		if (at)   /* (a card's own: in its Device section, which a card: pick above makes) */
			snprintf(store[k], sizeof store[k], "cardopt:%s:%s:%s=%s", kd, at + 1, o->name, o->value);
		else if (*o->key)
			snprintf(store[k], sizeof store[k], "drv:%s:%s=%s", o->key, o->name, o->value);
		else
			snprintf(store[k], sizeof store[k], "srv:%s=%s", o->name, o->value);
		argv[n++] = store[k++];
	}
	argv[n] = NULL;
	return argv;
}
