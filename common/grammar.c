#define _GNU_SOURCE
#include "grammar.h"
#include "config.h"
#include "spell.h"
#include "ui.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define PORT 8081   /* (LanguageTool's own) */
#define MAX_TEXT 40000
#define MAX_ANSWER (8 << 20)

static void (*on_change)(void);
static int state = GRAMMAR_OFF;

static long long now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static uint64_t hash(uint64_t h, const char *s, size_t n)
{
	for (size_t i = 0; i < n; i++)
		h = (h ^ (unsigned char)s[i]) * 1099511628211ull;
	return h;
}
#define HASH0 1469598103934665603ull

/* ---------- what's been checked, and what's to be ---------- */

typedef struct {
	char *s;
	int n, done;            /* (done: answered; else it's waiting) */
	uint64_t h;
	long long asked, used;  /* (when it was last asked about) */
	GrammarSpan *span;
	int nspan;
} Para;

enum { PARAS = 256 };
static Para para[PARAS];
static uint64_t ignored[256];
static int nignored;
static GrammarSpan *moved;   /* (a paragraph's as it was before it was typed in) */
static int moved_cap;

static void spans_free(GrammarSpan *g, int n)
{
	for (int i = 0; i < n; i++) {
		free(g[i].message);
		for (int k = 0; k < g[i].nrepl; k++)
			free(g[i].repl[k]);
	}
	free(g);
}

static void para_free(Para *p)
{
	free(p->s);
	spans_free(p->span, p->nspan);
	*p = (Para){0};
}

static void send_next(void *arg);
static int hurried;

static void soon(int ms)
{
	ui_timer_cancel(send_next, NULL);
	ui_timer(ms, send_next, NULL);
}

/* the answer about the text this one was before some of it was typed or taken out: the mistakes outside what changed,
   moved along with it */
static int as_before(const char *s, int n, const GrammarSpan **out)
{
	Para *best = NULL;
	int head = 0, tail = 0;
	for (int i = 0; i < PARAS; i++) {
		Para *p = &para[i];
		if (!p->done || !p->s || abs(p->n - n) > 200 || (best && p->used < best->used))
			continue;
		int m = p->n < n ? p->n : n, a = 0, b = 0;
		while (a < m && p->s[a] == s[a])
			a++;
		while (b < m - a && p->s[p->n - 1 - b] == s[n - 1 - b])
			b++;
		if (a + b >= m / 2 && a + b >= m - 100)
			best = p, head = a, tail = b;
	}
	if (!best || !best->nspan)
		return -1;
	if (best->nspan > moved_cap) {
		GrammarSpan *g = realloc(moved, sizeof *g * (size_t)best->nspan);
		if (!g)
			return -1;
		moved = g, moved_cap = best->nspan;
	}
	int k = 0;
	for (int i = 0; i < best->nspan; i++) {
		GrammarSpan g = best->span[i];
		if (g.at + g.len >= head && g.at < best->n - tail)
			continue;   /* (touched) */
		if (g.at + g.len >= head)
			g.at += n - best->n;
		moved[k++] = g;
	}
	best->used = now_ms();
	*out = moved;
	return k;
}

static Para *para_of(const char *s, int n)
{
	uint64_t h = hash(HASH0, s, (size_t)n);
	for (int i = 0; i < PARAS; i++)
		if (para[i].s && para[i].h == h && para[i].n == n && !memcmp(para[i].s, s, (size_t)n))
			return &para[i];
	return NULL;
}

static int checkable(int n) { return state >= GRAMMAR_STARTING && n >= 3 && n <= MAX_TEXT; }

int grammar_done(const char *s, int n)
{
	const Para *p = checkable(n) ? para_of(s, n) : NULL;
	return !checkable(n) || (p && p->done);
}

int grammar_text(const char *s, int n, const GrammarSpan **out)
{
	*out = NULL;
	if (!checkable(n))
		return 0;
	Para *p = para_of(s, n), *slot = &para[0];
	if (p) {
		p->asked = p->used = now_ms();
		if (!p->done)
			return as_before(s, n, out);
		*out = p->span;
		return p->nspan;
	}
	for (int i = 0; i < PARAS && slot->s; i++)
		if (!para[i].s || para[i].used < slot->used)
			slot = &para[i];
	int was = as_before(s, n, out);
	if (was >= 0 && slot->s)   /* (what it gives points into another paragraph's: that one was just used, so stays) */
		for (int i = 0; i < PARAS; i++)
			if (para[i].used < slot->used)
				slot = &para[i];
	para_free(slot);
	if ((slot->s = malloc((size_t)n + 1))) {
		memcpy(slot->s, s, (size_t)n);
		slot->s[n] = 0, slot->n = n, slot->h = hash(HASH0, s, (size_t)n);
		slot->asked = slot->used = now_ms();
		soon(hurried ? 1 : 600);
	}
	return was;
}

static uint64_t rule_of(const char *id, const char *words, int n)
{
	uint64_t h = hash(HASH0, id, strlen(id) + 1);
	return hash(h, words, (size_t)n);
}

static int is_ignored(uint64_t r)
{
	for (int i = 0; i < nignored && i < 256; i++)
		if (ignored[i] == r)
			return 1;
	return 0;
}

void grammar_ignore(const GrammarSpan *g)
{
	uint64_t r = g->rule;
	ignored[nignored++ % 256] = r;
	for (int i = 0; i < PARAS; i++)
		for (int k = para[i].nspan - 1; k >= 0; k--) {
			GrammarSpan *q = &para[i].span[k];
			if (q->rule != r)
				continue;
			free(q->message);
			for (int j = 0; j < q->nrepl; j++)
				free(q->repl[j]);
			memmove(q, q + 1, sizeof *q * (size_t)(para[i].nspan - k - 1));
			para[i].nspan--;
		}
	if (on_change)
		on_change();
}

/* ---------- LanguageTool's answer: JSON ---------- */

typedef struct { const char *p, *e; int depth; } Js;

static void js_space(Js *j)
{
	while (j->p < j->e && (*j->p == ' ' || *j->p == '\t' || *j->p == '\n' || *j->p == '\r'))
		j->p++;
}

static int js_is(Js *j, char c)
{
	js_space(j);
	if (j->p >= j->e || *j->p != c)
		return 0;
	j->p++;
	return 1;
}

static int hex4(const char *p, unsigned *v)
{
	*v = 0;
	for (int i = 0; i < 4; i++) {
		int c = p[i], d = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
		if (d < 0)
			return 0;
		*v = *v << 4 | (unsigned)d;
	}
	return 1;
}

/* a string into out (cut at n, never inside a character; out may be NULL); 0 when there's none */
static int js_string(Js *j, char *out, size_t n)
{
	if (!js_is(j, '"'))
		return 0;
	size_t o = 0;
	while (j->p < j->e && *j->p != '"') {
		char b[4];
		int l = 1;
		unsigned c = (unsigned char)*j->p++, d;
		if (c == '\\') {
			if (j->p >= j->e)
				return 0;
			c = (unsigned char)*j->p++;
			if (c == 'u') {
				if (j->e - j->p < 4 || !hex4(j->p, &c))
					return 0;
				j->p += 4;
				if (c >= 0xd800 && c < 0xdc00 && j->e - j->p >= 6 && j->p[0] == '\\' && j->p[1] == 'u' && hex4(j->p + 2, &d) &&
				    d >= 0xdc00 && d < 0xe000)
					c = 0x10000 + ((c - 0xd800) << 10) + (d - 0xdc00), j->p += 6;
				if (c < 0x20 || (c >= 0xd800 && c < 0xe000))
					c = ' ';
			} else
				c = c == 'n' || c == 't' || c == 'r' || c == 'b' || c == 'f' ? ' ' : c;
			if (c < 0x80)
				b[0] = (char)c;
			else if (c < 0x800)
				b[0] = (char)(0xc0 | c >> 6), b[1] = (char)(0x80 | (c & 0x3f)), l = 2;
			else if (c < 0x10000)
				b[0] = (char)(0xe0 | c >> 12), b[1] = (char)(0x80 | (c >> 6 & 0x3f)), b[2] = (char)(0x80 | (c & 0x3f)), l = 3;
			else
				b[0] = (char)(0xf0 | c >> 18), b[1] = (char)(0x80 | (c >> 12 & 0x3f)), b[2] = (char)(0x80 | (c >> 6 & 0x3f)),
				b[3] = (char)(0x80 | (c & 0x3f)), l = 4;
		} else {
			b[0] = (char)c;
			int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
			while (more-- && j->p < j->e && ((unsigned char)*j->p & 0xc0) == 0x80)
				b[l++] = *j->p++;
		}
		if (out && o + (size_t)l < n)
			memcpy(out + o, b, (size_t)l), o += (size_t)l;
		else
			n = 0;   /* (full: the rest passed over) */
	}
	if (out)
		out[o] = 0;
	return js_is(j, '"');
}

static int js_skip(Js *j)
{
	js_space(j);
	if (j->p >= j->e || ++j->depth > 64)
		return 0;
	int ok = 1;
	if (*j->p == '"')
		ok = js_string(j, NULL, 0);
	else if (*j->p == '{' || *j->p == '[') {
		char end = *j->p++ == '{' ? '}' : ']';
		if (!js_is(j, end))
			do {
				ok = (end == ']' || (js_string(j, NULL, 0) && js_is(j, ':'))) && js_skip(j);
			} while (ok && js_is(j, ','));
		else {
			j->depth--;
			return 1;
		}
		ok = ok && js_is(j, end);
	} else {
		const char *a = j->p;
		while (j->p < j->e && !strchr(",]} \t\r\n", *j->p))
			j->p++;
		ok = j->p > a;
	}
	j->depth--;
	return ok;
}

static int js_int(Js *j, int *v)
{
	js_space(j);
	const char *a = j->p;
	long long x = 0;
	while (j->p < j->e && *j->p >= '0' && *j->p <= '9' && x < 1000000000)
		x = x * 10 + *j->p++ - '0';
	*v = (int)x;
	return j->p > a;
}

/* an object's fields, one at a time: field(j, name, arg) reads the value (0: it isn't as it should be) */
static int js_object(Js *j, int (*field)(Js *j, const char *name, void *arg), void *arg)
{
	char name[32];
	if (!js_is(j, '{'))
		return 0;
	if (js_is(j, '}'))
		return 1;
	do {
		if (!js_string(j, name, sizeof name) || !js_is(j, ':') || !field(j, name, arg))
			return 0;
	} while (js_is(j, ','));
	return js_is(j, '}');
}

typedef struct {
	const char *s;           /* the paragraph */
	int n;
	GrammarSpan *span;
	int nspan, cap, whole;
	/* the one being read */
	int off, len, spelling;
	char message[400], rule[96], repl[GRAMMAR_REPL][120];
	int nrepl;
} Reading;

static int f_repl(Js *j, const char *name, void *arg)
{
	Reading *r = arg;
	if (strcmp(name, "value"))
		return js_skip(j);
	int keep = r->nrepl < GRAMMAR_REPL;
	if (!js_string(j, keep ? r->repl[r->nrepl] : NULL, sizeof r->repl[0]))
		return 0;
	r->nrepl += keep;
	return 1;
}

static int f_rule(Js *j, const char *name, void *arg)
{
	Reading *r = arg;
	char kind[32];
	if (!strcmp(name, "id"))
		return js_string(j, r->rule, sizeof r->rule);
	if (!strcmp(name, "issueType")) {
		if (!js_string(j, kind, sizeof kind))
			return 0;
		r->spelling = !strcmp(kind, "misspelling");
		return 1;
	}
	return js_skip(j);
}

static int f_match(Js *j, const char *name, void *arg)
{
	Reading *r = arg;
	if (!strcmp(name, "message"))
		return js_string(j, r->message, sizeof r->message);
	if (!strcmp(name, "offset"))
		return js_int(j, &r->off);
	if (!strcmp(name, "length"))
		return js_int(j, &r->len);
	if (!strcmp(name, "rule"))
		return js_object(j, f_rule, r);
	if (!strcmp(name, "replacements")) {
		if (!js_is(j, '['))
			return 0;
		if (js_is(j, ']'))
			return 1;
		do {
			if (!js_object(j, f_repl, r))
				return 0;
		} while (js_is(j, ','));
		return js_is(j, ']');
	}
	return js_skip(j);
}

/* where a character counted as Java counts them (UTF-16) is, in bytes */
static int byte_at(const char *s, int n, int units)
{
	int i = 0;
	while (i < n && units > 0) {
		unsigned char c = (unsigned char)s[i];
		int l = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc0 ? 2 : 1;
		units -= l == 4 ? 2 : 1;
		i += l;
	}
	return i < n ? i : n;
}

static void keep(Reading *r)
{
	int a = byte_at(r->s, r->n, r->off), b = byte_at(r->s, r->n, r->off + r->len);
	uint64_t rule = rule_of(r->rule, r->s + a, b - a);
	if (b <= a || r->spelling || !*r->message || is_ignored(rule))   /* (spelling's Enchant's to say) */
		return;
	if (r->nspan == r->cap) {
		GrammarSpan *g = realloc(r->span, sizeof *g * (size_t)(r->cap + 16));
		if (!g)
			return;
		r->span = g, r->cap += 16;
	}
	GrammarSpan g = {.at = a, .len = b - a, .rule = rule, .message = strdup(r->message)};
	if (!g.message)
		return;
	for (int i = 0; i < r->nrepl; i++)
		if ((g.repl[g.nrepl] = strdup(r->repl[i])))
			g.nrepl++;
	r->span[r->nspan++] = g;
}

static int f_top(Js *j, const char *name, void *arg)
{
	Reading *r = arg;
	if (strcmp(name, "matches"))
		return js_skip(j);
	if (!js_is(j, '['))
		return 0;
	r->whole = 1;
	if (js_is(j, ']'))
		return 1;
	do {
		r->off = r->len = r->spelling = r->nrepl = 0;
		*r->message = *r->rule = 0;
		if (!js_object(j, f_match, r))
			return 0;
		keep(r);
	} while (js_is(j, ','));
	return js_is(j, ']');
}

/* ---------- its server ---------- */

static int sock = -1, lock_fd = -1, tries;
static long long sent_at;
static Para *busy;          /* (the one being checked; its text could be forgotten meanwhile: h tells) */
static uint64_t busy_h;
static char *answer;
static size_t got, cap;

static void lock_path(char *out, size_t n)
{
	const char *run = getenv("XDG_RUNTIME_DIR");
	if (run && *run == '/')
		snprintf(out, n, "%s/deskpad-languagetool", run);
	else
		snprintf(out, n, "/tmp/deskpad-languagetool-%u", (unsigned)getuid());
}

static int is_it(pid_t pid)   /* (that process is a LanguageTool still) */
{
	char path[64], cmd[4096];
	snprintf(path, sizeof path, "/proc/%d/cmdline", (int)pid);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t n = fd < 0 ? -1 : read(fd, cmd, sizeof cmd);
	if (fd >= 0)
		close(fd);
	return n > 0 && memmem(cmd, (size_t)n, "languagetool", 12);
}

static pid_t read_pid(void)
{
	char b[16] = "";
	if (pread(lock_fd, b, sizeof b - 1, 0) <= 0)
		return 0;
	long p = atol(b);
	return p > 1 && p < INT_MAX ? (pid_t)p : 0;
}

/* started, unless another of our programs has already; what it's doing is kept in the lock's file: everyone using it
   holds the lock shared, so whoever finds itself the last one stops it */
static int start_server(void)
{
	char path[PATH_MAX];
	lock_path(path, sizeof path);
	strcat(path, ".start");
	int one = open(path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (one >= 0)
		flock(one, LOCK_EX);
	pid_t pid = read_pid();
	int ok = pid && is_it(pid);
	if (!ok) {
		char port[8];
		snprintf(port, sizeof port, "%d", PORT);
		int p[2];
		pid = pipe2(p, O_CLOEXEC) ? -1 : fork();
		if (pid == 0) {   /* (forked twice, so it's nobody's child to wait for) */
			setsid();
			pid_t g = fork();
			if (g == 0) {
				int null = open("/dev/null", O_RDWR);
				for (int i = 0; null >= 0 && i < 3; i++)
					dup2(null, i);
				setpgid(0, 0);
				setenv("JAVA_TOOL_OPTIONS", "-Xmx768m", 0);   /* (Java would take a quarter of the memory there is) */
				execlp("languagetool", "languagetool", "--http", "--port", port, (char *)NULL);
				_exit(127);
			}
			while (write(p[1], &g, sizeof g) < 0 && errno == EINTR)
				;
			_exit(0);
		}
		if (pid > 0) {
			pid_t g = 0;
			close(p[1]);
			if (read(p[0], &g, sizeof g) == sizeof g && g > 0) {
				char b[16];
				int n = snprintf(b, sizeof b, "%d\n", (int)g);
				ok = ftruncate(lock_fd, 0) == 0 && pwrite(lock_fd, b, (size_t)n, 0) == n;
			}
			close(p[0]);
			while (waitpid(pid, NULL, 0) < 0 && errno == EINTR)
				;
		} else if (pid < 0) {
			close(p[0]), close(p[1]);
		}
	}
	if (one >= 0)
		close(one);
	return ok;
}

static void set_state(int s)
{
	if (s == state)
		return;
	state = s;
	if (on_change)
		on_change();
}

static void hang_up(void)
{
	if (sock >= 0) {
		ui_unwatch(sock);
		close(sock);
	}
	sock = -1, busy = NULL;
}

static void received(void *arg)
{
	(void)arg;
	for (;;) {
		if (got + 65536 > cap) {
			char *m = cap < MAX_ANSWER ? realloc(answer, cap + 262144) : NULL;
			if (!m) {
				hang_up();
				soon(5000);
				return;
			}
			answer = m, cap += 262144;
		}
		ssize_t k = recv(sock, answer + got, cap - got - 1, MSG_DONTWAIT);
		if (k < 0 && (errno == EAGAIN || errno == EINTR))
			return;
		if (k <= 0)
			break;
		got += (size_t)k;
	}
	/* (all of it: the head, then JSON) */
	Para *p = busy;
	hang_up();
	answer[got] = 0;
	const char *body = strstr(answer, "\r\n\r\n");
	int ok = got > 12 && !strncmp(answer, "HTTP/1.", 7) && !strncmp(answer + 8, " 200", 4) && body;
	if (p && p->s && p->h == busy_h && !p->done) {
		Reading r = {.s = p->s, .n = p->n};
		Js j = {.p = ok ? body + 4 : NULL, .e = answer + got};
		if (ok)
			js_object(&j, f_top, &r);
		p->done = 1;   /* (one it couldn't answer about isn't asked again) */
		p->span = r.span, p->nspan = r.nspan;
	}
	if (on_change)
		on_change();
	soon(1);
}

static int dial(void)
{
	int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(PORT), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	struct timeval t = {.tv_usec = 300000};
	if (fd < 0)
		return -1;
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof t);
	if (connect(fd, (struct sockaddr *)&a, sizeof a)) {
		close(fd);
		return -1;
	}
	return fd;
}

/* LanguageTool's name for a language: the variety only where it has several */
static void lt_language(const char *code, char *out, size_t n)
{
	static const char *const several[] = {"en", "de", "pt", "ca"};
	int l = (int)strcspn(code, "_-.");
	snprintf(out, n, "%.*s", l, code);
	for (size_t i = 0; i < sizeof several / sizeof *several; i++)
		if (!strcmp(out, several[i]) && code[l] && strlen(code + l + 1) == 2)
			snprintf(out, n, "%.*s-%s", l, code, code + l + 1);
}

static int send_all(int fd, const char *s, size_t n)
{
	while (n) {
		ssize_t k = send(fd, s, n, MSG_NOSIGNAL);
		if (k <= 0)
			return 0;
		s += k, n -= (size_t)k;
	}
	return 1;
}

static int ask(Para *p)
{
	char lang[16], head[256];
	char *b = malloc((size_t)p->n * 3 + 128);
	if (!b)
		return 0;
	lt_language(spell_language_of(p->s, p->n), lang, sizeof lang);
	int l = sprintf(b, "language=%s&disabledCategories=TYPOS&text=", lang);
	for (int i = 0; i < p->n; i++) {
		unsigned char c = (unsigned char)p->s[i];
		if ((c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z'))
			b[l++] = (char)c;
		else
			l += sprintf(b + l, "%%%02X", c);
	}
	int h = snprintf(head, sizeof head, "POST /v2/check HTTP/1.0\r\nHost: 127.0.0.1:%d\r\nContent-Type: "
	                 "application/x-www-form-urlencoded\r\nContent-Length: %d\r\nConnection: close\r\n\r\n", PORT, l);
	int ok = send_all(sock, head, (size_t)h) && send_all(sock, b, (size_t)l);
	free(b);
	return ok;
}

/* the next paragraph waiting, asked about: the one looked at last first; those nobody looks at any more (scrolled
   away, or typed in since) forgotten */
static void send_next(void *arg)
{
	(void)arg;
	if (state < GRAMMAR_STARTING)
		return;
	if (sock >= 0) {
		if (now_ms() - sent_at > 60000) {   /* (no answer: it's given up on, and asked again) */
			hang_up();
			soon(1000);
		} else
			soon(5000);
		return;
	}
	long long last = 0;
	Para *next = NULL;
	for (int i = 0; i < PARAS; i++)
		if (para[i].s && !para[i].done && para[i].asked > last)
			last = para[i].asked;
	for (int i = 0; i < PARAS; i++) {
		if (!para[i].s || para[i].done)
			continue;
		if (para[i].asked < last - 1200)
			para_free(&para[i]);
		else if (!next || para[i].asked > next->asked)
			next = &para[i];
	}
	if (state == GRAMMAR_READY && !next)
		return;
	if ((sock = dial()) < 0) {
		if (tries++ == 0 || (tries % 60 == 0 && tries < 200))
			if (!start_server()) {
				set_state(GRAMMAR_NONE);
				return;
			}
		if (tries > 200) {
			set_state(GRAMMAR_NONE);
			return;
		}
		if (state == GRAMMAR_READY)
			set_state(GRAMMAR_STARTING);
		soon(1000);
		return;
	}
	tries = 0;
	if (!next) {
		hang_up();
		set_state(GRAMMAR_READY);
		return;
	}
	got = 0, busy = next, busy_h = next->h, sent_at = now_ms();
	if (!ask(next) || ui_watch(sock, received, NULL) < 0) {
		hang_up();
		soon(2000);
		return;
	}
	soon(5000);   /* (to see that it answers) */
	set_state(GRAMMAR_READY);
}

int grammar_available(void)
{
	if (state >= GRAMMAR_STARTING || config_in_path("languagetool"))
		return 1;
	int fd = dial();   /* (one of the user's own, running) */
	if (fd >= 0)
		close(fd);
	return fd >= 0;
}

void grammar_stop(void)
{
	if (state >= GRAMMAR_STARTING)
		state = GRAMMAR_OFF;
	hang_up();
	ui_timer_cancel(send_next, NULL);
	if (lock_fd < 0)
		return;
	if (flock(lock_fd, LOCK_EX | LOCK_NB) == 0) {   /* (nobody else is using it) */
		pid_t pid = read_pid();
		if (pid && is_it(pid))
			kill(-pid, SIGTERM);
		if (ftruncate(lock_fd, 0)) {
		}
	}
	close(lock_fd);
	lock_fd = -1;
}

void grammar_start(void (*changed)(void))
{
	static int once;
	on_change = changed;
	if (state >= GRAMMAR_STARTING)
		return;
	if (!grammar_available()) {
		state = GRAMMAR_NONE;
		return;
	}
	char path[PATH_MAX];
	lock_path(path, sizeof path);
	if (lock_fd < 0)   /* (still held after it couldn't be started) */
		lock_fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (lock_fd < 0 || flock(lock_fd, LOCK_SH)) {   /* (waits only while the last one is stopping it) */
		if (lock_fd >= 0)
			close(lock_fd);
		lock_fd = -1;
		state = GRAMMAR_OFF;
		return;
	}
	if (!once++)
		atexit(grammar_stop);
	state = GRAMMAR_STARTING, tries = 0;
	soon(50);
}

int grammar_state(void) { return state; }

void grammar_hurry(int on) { hurried = on; }
