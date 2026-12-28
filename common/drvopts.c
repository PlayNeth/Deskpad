/* The OpenGL driver's own options: see drvopts.h. */
#define _GNU_SOURCE
#include "drvopts.h"
#include "util.h"
#include "xml.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define MOST_OPTIONS 1000
#define MOST_CHOICES 64

int drv_name_ok(const char *s)
{
	size_t n = strspn(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_");
	return n && !s[n] && n < DRV_NAME && !(*s >= '0' && *s <= '9');
}

int drv_left_out(const char *name)
{
	static const char *const out[] = {"vblank_mode", "adaptive_sync",   /* (Vertical sync, FreeSync) */
	                                  "radeonsi_halt_shaders"};         /* (it hangs the card, and only that: for who debugs the driver) */
	for (size_t i = 0; i < sizeof out / sizeof *out; i++)
		if (!strcmp(name, out[i]))
			return 1;
	return 0;
}

/* a number as Mesa reads one (0x: hexadecimal, 0: octal; a point, whatever the language): 1 when all of it is one. No
   strtod, which goes by the language */
static int number(const char *s, int type, long double *out)
{
	int neg = *s == '-';
	uint64_t v = 0;
	if (*s == '-' || *s == '+') {
		if (type == DRV_UINT)
			return 0;
		s++;
	}
	if (type == DRV_FLOAT) {
		long double f = 0, unit = 1;
		int digits = 0, point = 0;
		for (; *s; s++) {
			if (*s == '.' && !point)
				point = 1;
			else if (*s >= '0' && *s <= '9' && ++digits <= 30)
				f = point ? f + (*s - '0') * (unit /= 10) : f * 10 + (*s - '0');
			else
				return 0;
		}
		*out = neg ? -f : f;
		return digits > 0;
	}
	unsigned base = 10;
	if (*s == '0' && (s[1] == 'x' || s[1] == 'X'))
		base = 16, s += 2;
	else if (*s == '0' && s[1])
		base = 8, s++;
	if (!*s)
		return 0;
	for (; *s; s++) {
		int d = hexval((unsigned char)*s);
		if (d < 0 || (unsigned)d >= base || v > (UINT64_MAX - (unsigned)d) / base)
			return 0;
		v = v * base + (unsigned)d;
	}
	if (type != DRV_UINT && v > (uint64_t)INT32_MAX + (neg != 0))   /* (Mesa's are ints: a longer one would become another) */
		return 0;
	*out = neg ? -(long double)v : (long double)v;
	return 1;
}

int drv_value_ok(const DrvOption *o, const char *v)
{
	long double n;
	if (o->type == DRV_BOOL)
		return !strcmp(v, "true") || !strcmp(v, "false");   /* (no other word, and no 1 or 0, is taken) */
	if (o->type == DRV_STRING) {
		for (const char *s = v; *s; s++)
			if ((unsigned char)*s < 0x20 || *s == 0x7f)
				return 0;
		return strlen(v) <= 1024;   /* (Mesa's own limit) */
	}
	return number(v, o->type, &n) && (!o->ranged || (n >= o->lo && n <= o->hi));
}

const DrvOption *drv_find(const DrvOptions *o, const char *name)
{
	for (int i = 0; i < o->n; i++)
		if (!strcmp(o->opts[i].name, name))
			return &o->opts[i];
	return NULL;
}

/* ---------- the answer read ---------- */

static void free_option(DrvOption *p)
{
	for (int i = 0; i < p->nchoices; i++)
		free(p->choices[i].value), free(p->choices[i].text);
	free(p->choices);
	free(p->text), free(p->def), free(p->lo_text), free(p->hi_text);
}

void drv_free(DrvOptions *o)
{
	for (int i = 0; i < o->n; i++)
		free_option(&o->opts[i]);
	free(o->opts);
	for (int i = 0; i < o->nsections; i++)
		free(o->sections[i]);
	o->opts = NULL, o->n = o->nsections = 0;
}

/* words to be shown: on one line, and UTF-8 */
static char *words(const char *s)
{
	char *t = xstrdup(s ? s : "");
	int utf8 = utf8_is(t, strlen(t));
	for (char *c = t; *c; c++)
		if ((unsigned char)*c < 0x20 || *c == 0x7f)
			*c = ' ';
		else if (!utf8 && (*c & 0x80))
			*c = '?';
	return t;
}

static void replace(char **p, char *with)
{
	free(*p);
	*p = with;
}

static int type_of(const char *t)
{
	static const char *const names[] = {"bool", "int", "uint64", "float", "enum", "string"};   /* (as DRV_...) */
	for (int i = 0; t && i < 6; i++)
		if (!strcmp(t, names[i]))
			return i;
	return -1;
}

static int section(DrvOptions *o, const char *text)
{
	char *w = words(text);
	for (int i = 0; i < o->nsections; i++)
		if (!strcmp(o->sections[i], w)) {   /* (a driver's own come in a second "Performance") */
			free(w);
			return i;
		}
	if (o->nsections == DRV_SECTIONS) {
		free(w);
		return DRV_SECTIONS - 1;
	}
	o->sections[o->nsections] = w;
	return o->nsections++;
}

/* an <option>: its place, NULL when it's one to pass over. The driver's own after those of every driver's, with another
   default, is the one that counts */
static DrvOption *option(DrvOptions *o, const Xml *x, int sec)
{
	const char *name = xml_attr(x, "name"), *def = xml_attr(x, "default"), *valid = xml_attr(x, "valid");
	int type = type_of(xml_attr(x, "type"));
	if (!name || !def || type < 0 || !drv_name_ok(name) || drv_left_out(name))
		return NULL;
	DrvOption *p = (DrvOption *)drv_find(o, name);
	if (p && p->type != type)
		return NULL;
	if (!p) {
		if (o->n == MOST_OPTIONS)
			return NULL;
		if (!(o->n & 63))
			o->opts = grown(o->opts, (size_t)(o->n + 64) * sizeof *o->opts);
		p = &o->opts[o->n];
		memset(p, 0, sizeof *p);
		snprintf(p->name, sizeof p->name, "%s", name);
		p->type = type, p->section = sec, p->seq = o->n++;
	}
	replace(&p->def, words(def));
	const char *colon = valid ? strchr(valid, ':') : NULL;
	p->ranged = 0;
	if (colon && type != DRV_BOOL && type != DRV_STRING) {
		char *lo = words(valid), *hi = xstrdup(lo + (colon - valid) + 1);
		lo[colon - valid] = 0;
		replace(&p->lo_text, lo), replace(&p->hi_text, hi);
		p->ranged = number(lo, type, &p->lo) && number(hi, type, &p->hi) && p->lo < p->hi;
	}
	return p;
}

static void choice(DrvOption *p, const Xml *x)
{
	const char *v = xml_attr(x, "value"), *t = xml_attr(x, "text");
	if (p->type != DRV_ENUM || !v || !t || !drv_value_ok(p, v) || p->nchoices == MOST_CHOICES)
		return;
	for (int i = 0; i < p->nchoices; i++)
		if (!strcmp(p->choices[i].value, v))
			return;
	p->choices = grown(p->choices, (size_t)(p->nchoices + 1) * sizeof *p->choices);
	p->choices[p->nchoices].value = xstrdup(v);
	p->choices[p->nchoices++].text = words(t);
}

typedef struct { const char *at; size_t left; } Text;

static size_t text_read(void *arg, char *buf, size_t n)
{
	Text *t = arg;
	if (n > t->left)
		n = t->left;
	memcpy(buf, t->at, n);
	t->at += n, t->left -= n;
	return n;
}

static int by_section(const void *a, const void *b)
{
	const DrvOption *x = a, *y = b;
	return x->section != y->section ? x->section - y->section : x->seq - y->seq;
}

static int read_xml(DrvOptions *o, const char *xml)
{
	/* (it begins with a DTD of its own, which says nothing that isn't known: what's before the <driinfo> isn't read at
	   all, so no DTD ever is; one further on ends it, as in any other document) */
	const char *root = strstr(xml, "<driinfo");
	if (!root)
		return DRV_BAD;
	Text t = {root, strlen(root)};
	Xml x;
	if (xml_open(&x, text_read, &t) != 0)
		return DRV_BAD;
	DrvOption *p = NULL;
	int in_option = 0, sec = -1, k, whole = 0;
	while (!whole && (k = xml_next(&x)) > XML_DONE) {
		if (k == XML_END) {
			if (!strcmp(x.name, "option"))
				p = NULL, in_option = 0;
			whole = !strcmp(x.name, "driinfo");
		} else if (k == XML_START) {
			if (!strcmp(x.name, "section"))
				sec = -1;
			else if (!strcmp(x.name, "option")) {
				in_option = 1;
				p = option(o, &x, sec >= 0 ? sec : (sec = section(o, "")));
			} else if (!strcmp(x.name, "enum") && p)
				choice(p, &x);
			else if (!strcmp(x.name, "description")) {   /* (older ones have it in some languages: English, or the first) */
				const char *lang = xml_attr(&x, "lang"), *text = xml_attr(&x, "text");
				int en = lang && !strcmp(lang, "en");
				if (!in_option && text && (sec < 0 || en))
					sec = section(o, text);
				else if (p && text && (!p->text || en))
					replace(&p->text, words(text));
			}
		}
	}
	xml_close(&x);
	for (int i = 0; i < o->n; i++)
		if (!o->opts[i].text)
			o->opts[i].text = xstrdup(o->opts[i].name);
	if (o->n)
		qsort(o->opts, (size_t)o->n, sizeof *o->opts, by_section);
	return whole && o->n ? DRV_OK : DRV_BAD;
}

int drv_parse(DrvOptions *o, const char *text)
{
	static const struct { const char *word; int status; } says[] = {
	    {"ok ", DRV_OK}, {"no-egl", DRV_NO_EGL}, {"no-display", DRV_NO_DISPLAY}, {"not-mesa", DRV_NOT_MESA}};
	memset(o, 0, sizeof *o);
	o->status = DRV_NO_ANSWER;
	const char *a = text;   /* (its line: something else may have been said before it, by the loader say) */
	while (strncmp(a, "deskpad-driver: ", 16)) {
		if (!(a = strchr(a, '\n')))
			return o->status;
		a++;
	}
	a += 16;
	o->status = DRV_BAD;
	size_t len = strcspn(a, "\n");
	for (size_t i = 0; i < sizeof says / sizeof *says; i++) {
		size_t l = strlen(says[i].word);
		if (strncmp(a, says[i].word, l))
			continue;
		o->status = says[i].status;
		char line[64];
		snprintf(line, sizeof line, "%.*s", len - l < 63 ? (int)(len - l) : 63, a + l);
		char *w = words(trimmed(line));
		snprintf(o->driver, sizeof o->driver, "%s", w);
		free(w);
	}
	if (o->status == DRV_OK) {
		o->status = strlen(a) > DRV_ANSWER ? DRV_BAD : read_xml(o, a + len);
		if (o->status != DRV_OK)
			drv_free(o);
	}
	return o->status;
}

/* ---------- asked ---------- */

void drv_helper(char *out, size_t n)
{
	char self[PATH_MAX], beside[PATH_MAX + 16];
	ssize_t l = readlink("/proc/self/exe", self, sizeof self - 1);
	self[l > 0 ? l : 0] = 0;
	char *slash = strrchr(self, '/');
	if (slash) {
		slash[1] = 0;
		snprintf(beside, sizeof beside, "%sdeskpad-run", self);
		if (access(beside, X_OK) == 0 && strlen(beside) < n) {
			snprintf(out, n, "%s", beside);
			return;
		}
	}
	snprintf(out, n, "deskpad-run");
}

int drv_ask(DrvOptions *o, int ms)
{
	char prog[PATH_MAX + 16];
	int p[2];
	drv_helper(prog, sizeof prog);
	memset(o, 0, sizeof *o);
	o->status = DRV_NO_ANSWER;
	if (pipe2(p, O_CLOEXEC) != 0)
		return o->status;
	pid_t pid = fork();
	if (pid == 0) {
		int nul = open("/dev/null", O_RDWR);
		if (nul >= 0)
			dup2(nul, 0), dup2(nul, 2);
		dup2(p[1], 1);
		unsetenv("LD_PRELOAD");   /* (Steam's overlay and the like: it's no game) */
		execlp(prog, prog, "--driver-options", (char *)NULL);
		_exit(127);
	}
	close(p[1]);
	char *buf = pid > 0 ? malloc(DRV_ANSWER + 2) : NULL;
	size_t n = 0;
	long long until = now_ms() + ms;
	int ended = 0;
	while (buf && !ended && n <= DRV_ANSWER) {
		long long left = until - now_ms();
		struct pollfd f = {.fd = p[0], .events = POLLIN};
		int r = left > 0 ? poll(&f, 1, (int)left) : 0;
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			break;
		ssize_t got = read(p[0], buf + n, DRV_ANSWER + 1 - n);
		if (got > 0)
			n += (size_t)got;
		else if (got == 0 || errno != EINTR)
			ended = 1;
	}
	close(p[0]);
	if (pid > 0) {
		if (!ended)
			kill(pid, SIGKILL);
		/* (one the kernel holds, in the card's driver, isn't waited for: the program is to start all the same) */
		for (int i = 0; i < 100; i++) {
			pid_t r = waitpid(pid, NULL, WNOHANG);
			if (r > 0 || (r < 0 && errno != EINTR))
				break;
			usleep(10000);
		}
	}
	if (buf && (ended || n > DRV_ANSWER)) {
		buf[n] = 0;
		drv_parse(o, buf);
	}
	free(buf);
	return o->status;
}
