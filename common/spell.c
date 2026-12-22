#define _GNU_SOURCE
#include "spell.h"
#include "config.h"
#include "i18n.h"
#include "ui.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wctype.h>

/* ---------- Enchant, when it's installed ---------- */

typedef void (*DictFn)(const char *tag, const char *name, const char *desc, const char *file, void *arg);
static struct {
	void *lib;
	int tried;
	void *(*init)(void);
	void (*end)(void *b);
	void *(*request)(void *b, const char *tag);
	void (*release)(void *b, void *d);
	int (*exists)(void *b, const char *tag);
	void (*list)(void *b, DictFn fn, void *arg);
	int (*check)(void *d, const char *w, ssize_t n);
	char **(*suggest)(void *d, const char *w, ssize_t n, size_t *count);
	void (*free_list)(void *d, char **list);
} en;

static int enchant(void)
{
	if (en.tried)
		return en.lib != NULL;
	en.tried = 1;
	void *lib = dlopen("libenchant-2.so.2", RTLD_NOW | RTLD_LOCAL);
	if (!lib)
		return 0;
	int ok = 1;
#define SYM(field, name) ok &= (*(void **)&en.field = dlsym(lib, "enchant_" name)) != NULL
	SYM(init, "broker_init");
	SYM(end, "broker_free");
	SYM(request, "broker_request_dict");
	SYM(release, "broker_free_dict");
	SYM(exists, "broker_dict_exists");
	SYM(list, "broker_list_dicts");
	SYM(check, "dict_check");
	SYM(suggest, "dict_suggest");
	SYM(free_list, "dict_free_string_list");
#undef SYM
	if (ok)
		en.lib = lib;
	else
		dlclose(lib);
	return ok;
}

/* ---------- the settings, and your words ---------- */

static void conf_path(char *out, size_t n) { config_path(out, n, "spelling.conf"); }
static void words_path(char *out, size_t n) { config_path(out, n, "dictionary.txt"); }

static int read_chosen(char out[][16], int max)   /* (0: none chosen) */
{
	char path[PATH_MAX], v[256];
	conf_path(path, sizeof path);
	Config *c = config_load(path);
	snprintf(v, sizeof v, "%s", config_get(c, "spelling", "languages", ""));
	config_free(c);
	int n = 0;
	for (char *save, *t = strtok_r(v, " ,", &save); t && n < max; t = strtok_r(NULL, " ,", &save))
		if (strlen(t) < 16)
			strcpy(out[n++], t);
	return n;
}

int spell_chosen(char out[][16], int max)
{
	int n = read_chosen(out, max);
	if (n || max < 1)
		return n;
	const char *l = i18n_language();   /* ("pt_BR.UTF-8") */
	size_t k = strcspn(l, ".@");
	if (k < 2 || k > 15 || !strncmp(l, "POSIX", 5))
		l = "en_US", k = 5;
	memcpy(out[0], l, k), out[0][k] = 0;
	return 1;
}

int spell_choose(char codes[][16], int n)
{
	char path[PATH_MAX], v[SPELL_LANGS * 17 + 1] = "";
	for (int i = 0; i < n && i < SPELL_LANGS; i++) {
		size_t l = strlen(v);
		snprintf(v + l, sizeof v - l, "%s%s", l ? " " : "", codes[i]);
	}
	conf_path(path, sizeof path);
	Config *c = config_load(path);
	config_set(c, "spelling", "languages", v);
	int bad = config_save(c, path);
	config_free(c);
	return bad;
}

static int by_word(const void *a, const void *b)
{
	return i18n_collate(*(char *const *)a, *(char *const *)b);
}

int spell_words(char ***out)
{
	char path[PATH_MAX];
	words_path(path, sizeof path);
	char *all = config_read_text(path, 4 << 20), **w = NULL;
	int n = 0, cap = 0;
	for (char *save, *t = all ? strtok_r(all, "\r\n", &save) : NULL; t; t = strtok_r(NULL, "\r\n", &save)) {
		if (!*t || strlen(t) >= SPELL_WORD)
			continue;
		if (n == cap) {
			char **m = realloc(w, sizeof *w * (size_t)(cap = cap ? cap * 2 : 64));
			if (!m)
				break;
			w = m;
		}
		if (!(w[n] = strdup(t)))
			break;
		n++;
	}
	free(all);
	if (n)
		qsort(w, (size_t)n, sizeof *w, by_word);
	*out = w;
	return n;
}

void spell_words_free(char **w, int n)
{
	for (int i = 0; i < n; i++)
		free(w[i]);
	free(w);
}

int spell_words_save(char *const *w, int n)
{
	char path[PATH_MAX];
	words_path(path, sizeof path);
	return config_save_lines(path, w, n);
}

/* ---------- the dictionaries, read on a thread (a large one takes half a second) ---------- */

typedef struct {
	void *broker, *dict[SPELL_LANGS];
	char code[SPELL_LANGS][16];
	int n;
} Dicts;

static Dicts now;             /* the ones asked */
static Dicts made;            /* (the thread's, until it's done) */
static int loading, again, started, ready, pipe_fd[2] = {-1, -1}, note_fd = -1;
static void (*on_ready)(void);
static struct { long long conf, words; } seen;   /* (the files' times when they were read) */
static char **mine, **ignored;
static int nmine, nignored;

/* the verdicts given, by the word's hash: a page is drawn many times over */
enum { SLOTS = 8192 };
static struct { uint64_t h; int ok; } slot[SLOTS];

static void forget_verdicts(void) { memset(slot, 0, sizeof slot); }

static uint64_t hash(const char *s, int n)
{
	uint64_t h = 1469598103934665603ull;
	for (int i = 0; i < n; i++)
		h = (h ^ (unsigned char)s[i]) * 1099511628211ull;
	return h ? h : 1;
}

static long long file_time(void (*path)(char *, size_t))
{
	char p[PATH_MAX];
	struct stat st;
	path(p, sizeof p);
	return stat(p, &st) ? 0 : (long long)st.st_mtim.tv_sec * 1000000000 + st.st_mtim.tv_nsec + st.st_size;
}

static void drop(Dicts *d)
{
	for (int i = 0; i < d->n; i++)
		en.release(d->broker, d->dict[i]);
	if (d->broker)
		en.end(d->broker);
	*d = (Dicts){0};
}

/* a language's dictionary: its own, else the same language's from anywhere (pt for pt_BR, en_US for en_IE) */
typedef struct { const char *want; char found[16]; } Any;

static void same_language(const char *tag, const char *name, const char *desc, const char *file, void *arg)
{
	(void)name, (void)desc, (void)file;
	Any *a = arg;
	size_t l = strcspn(a->want, "_-");
	if (!*a->found && !strncmp(tag, a->want, l) && (!tag[l] || tag[l] == '_') && strlen(tag) < sizeof a->found)
		strcpy(a->found, tag);
}

static int find_dict(void *broker, const char *code, char out[16])
{
	Any a = {.want = code};
	if (en.exists(broker, code))
		snprintf(a.found, sizeof a.found, "%s", code);
	else
		en.list(broker, same_language, &a);
	strcpy(out, a.found);
	return *a.found != 0;
}

static void *load(void *arg)
{
	(void)arg;
	char tag[16];
	made.broker = en.init();
	int n = made.n;
	made.n = 0;
	for (int i = 0; made.broker && i < n; i++) {
		void *d = find_dict(made.broker, made.code[i], tag) ? en.request(made.broker, tag) : NULL;
		if (d) {
			made.dict[made.n] = d;
			memmove(made.code[made.n++], made.code[i], 16);
		}
	}
	while (write(pipe_fd[1], "", 1) < 0)
		;
	return NULL;
}

static void read_words(void)
{
	seen.words = file_time(words_path);
	spell_words_free(mine, nmine);
	nmine = spell_words(&mine);
	forget_verdicts();
}

static void begin(void)
{
	if (loading) {
		again = 1;
		return;
	}
	seen.conf = file_time(conf_path);
	made = (Dicts){0};
	made.n = spell_chosen(made.code, SPELL_LANGS);
	pthread_t t;
	pthread_attr_t a;
	pthread_attr_init(&a);
	pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
	loading = pthread_create(&t, &a, load, NULL) == 0;
	pthread_attr_destroy(&a);
}

static void loaded(void *arg)
{
	(void)arg;
	char c;
	if (read(pipe_fd[0], &c, 1) != 1)
		return;
	loading = 0;
	drop(&now);
	now = made;
	made = (Dicts){0};
	ready = now.n > 0;
	forget_verdicts();
	if (again) {
		again = 0;
		begin();
	}
	if (on_ready)
		on_ready();
}

/* the settings changed elsewhere (Control Panel, another program's Add to Dictionary): their folder's watched */
static void look(void *arg)
{
	(void)arg;
	char ev[4096];
	while (read(note_fd, ev, sizeof ev) > 0)
		;
	if (file_time(conf_path) != seen.conf)
		begin();
	if (file_time(words_path) != seen.words) {
		read_words();
		if (on_ready)
			on_ready();
	}
}

void spell_start(void (*cb)(void))
{
	on_ready = cb;
	if (started || !enchant())
		return;
	if (pipe2(pipe_fd, O_CLOEXEC) || ui_watch(pipe_fd[0], loaded, NULL) < 0)
		return;
	started = 1;
	read_words();
	begin();
	char dir[PATH_MAX];
	config_path(dir, sizeof dir, "");
	if ((note_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC)) >= 0 &&
	    (inotify_add_watch(note_fd, dir, IN_MOVED_TO | IN_CLOSE_WRITE | IN_DELETE) < 0 || ui_watch(note_fd, look, NULL) < 0)) {
		close(note_fd);
		note_fd = -1;
	}
}

int spell_ready(void) { return ready; }

int spell_available(void)
{
	if (ready)
		return 1;
	if (!enchant())
		return 0;
	char code[SPELL_LANGS][16], tag[16];
	int n = spell_chosen(code, SPELL_LANGS), found = 0;
	void *b = en.init();
	for (int i = 0; b && i < n && !found; i++)
		found = find_dict(b, code[i], tag);
	if (b)
		en.end(b);
	return found;
}

/* ---------- words ---------- */

/* the character at s[i] (a byte that isn't UTF-8: itself, never a letter); *len its bytes */
static unsigned at(const char *s, int n, int i, int *len)
{
	unsigned char c = (unsigned char)s[i];
	int l = c < 0x80 ? 1 : c >= 0xf0 && c < 0xf8 ? 4 : c >= 0xe0 && c < 0xf0 ? 3 : c >= 0xc2 && c < 0xe0 ? 2 : 0;
	*len = 1;
	if (l == 1)
		return c;
	if (!l || i + l > n)
		return 0xfffd;
	unsigned cp = c & (0xffu >> (l + 1));
	for (int k = 1; k < l; k++) {
		if (((unsigned char)s[i + k] & 0xc0) != 0x80)
			return 0xfffd;
		cp = cp << 6 | ((unsigned char)s[i + k] & 0x3f);
	}
	if ((l == 3 && (cp < 0x800 || (cp >= 0xd800 && cp < 0xe000))) || (l == 4 && (cp < 0x10000 || cp > 0x10ffff)))
		return 0xfffd;
	*len = l;
	return cp;
}

enum { LATIN = 1, GREEK, CYRILLIC, HEBREW, ARABIC, HANGUL, OTHER };

static int script(unsigned cp)
{
	return cp < 0x370 || (cp >= 0x1e00 && cp < 0x1f00) ? LATIN : cp < 0x400 || (cp >= 0x1f00 && cp < 0x2000) ? GREEK
	       : cp < 0x530 ? CYRILLIC : cp >= 0x590 && cp < 0x600 ? HEBREW : cp >= 0x600 && cp < 0x780 ? ARABIC
	       : cp >= 0xac00 && cp < 0xd7b0 ? HANGUL : OTHER;
}

static int script_of(const char *code)
{
	static const struct { const char *langs; int script; } s[] = {
	    {"ru uk be bg sr mk kk ky mn tg tt ", CYRILLIC}, {"ar fa ur ps ug ckb ", ARABIC}, {"he yi ", HEBREW}, {"el ", GREEK},
	    {"ko ", HANGUL}, {"hi mr ne bn as gu pa or ta te kn ml si hy ka am ", OTHER}};
	char k[6];
	snprintf(k, sizeof k, "%.*s ", (int)(strcspn(code, "_-") < 4 ? strcspn(code, "_-") : 4), code);
	for (size_t i = 0; i < sizeof s / sizeof *s; i++)
		if (strstr(s[i].langs, k))
			return s[i].script;
	return LATIN;
}

/* (Chinese, Japanese, Thai: no spaces between the words, nothing here to find them by) */
static int unspaced(unsigned cp)
{
	return (cp >= 0xe00 && cp < 0x1000) || (cp >= 0x1780 && cp < 0x1800) || (cp >= 0x2e80 && cp < 0xa4d0) ||
	       (cp >= 0xf900 && cp < 0xfb00) || (cp >= 0xff66 && cp < 0xffa0) || cp >= 0x1b000;
}

static int mark(unsigned cp)   /* (written on the letter before) */
{
	return (cp >= 0x300 && cp < 0x370) || (cp >= 0x591 && cp < 0x5c8) || (cp >= 0x64b && cp < 0x660) || cp == 0x670 ||
	       cp == 0x640 || (cp >= 0x900 && cp < 0xe00 && !iswalnum((wint_t)cp));
}

static int letter(unsigned cp)
{
	return cp < 0x80 ? (cp | 32) >= 'a' && (cp | 32) <= 'z' : cp != 0xfffd && !unspaced(cp) && (iswalpha((wint_t)cp) || mark(cp));
}

static int apostrophe(unsigned cp) { return cp == '\'' || cp == 0x2019; }

static int listed(char *const *list, int n, const char *w, int len)
{
	char low[SPELL_WORD * 2], z[SPELL_WORD];
	snprintf(z, sizeof z, "%.*s", len, w);
	i18n_fold(z, low, sizeof low);
	for (int i = 0; i < n; i++)   /* ("deskpad" added: Deskpad is right too; "PlayNeth" added: that alone) */
		if (!strcmp(list[i], z) || !strcmp(list[i], low))
			return 1;
	return 0;
}

static int known(const char *w, int n)
{
	if (listed(mine, nmine, w, n) || listed(ignored, nignored, w, n))
		return 1;
	for (int i = 0; i < now.n; i++)
		if (en.check(now.dict[i], w, n) == 0)
			return 1;
	return 0;
}

int spell_ok(const char *w, int n)
{
	if (!ready || !w || n <= 0 || n >= SPELL_WORD)
		return 1;
	uint64_t h = hash(w, n);
	unsigned k = (unsigned)(h ^ h >> 32) % SLOTS;
	if (slot[k].h == h)
		return slot[k].ok;
	int ok = known(w, n);
	if (!ok) {   /* (a curly apostrophe a dictionary has only straight) */
		const char *q = memmem(w, (size_t)n, "\xe2\x80\x99", 3);
		if (q) {
			char s[SPELL_WORD];
			int a = (int)(q - w);
			memcpy(s, w, (size_t)a);
			s[a] = '\'';
			memcpy(s + a + 1, q + 3, (size_t)(n - a - 3));
			ok = known(s, n - 2);
		}
	}
	if (!ok && n > 2 && w[n - 1] == 's') {   /* (Deskpad's: a word of yours, someone's) */
		int k = w[n - 2] == '\'' ? 2 : n > 4 && !memcmp(w + n - 4, "\xe2\x80\x99", 3) ? 4 : 0;
		ok = k && (listed(mine, nmine, w, n - k) || listed(ignored, nignored, w, n - k));
	}
	if (!ok) {   /* (joined words the dictionary hasn't as one: each part right) */
		int a = 0, parts = 0, all = 1;
		for (int i = 0; i <= n; i++)
			if (i == n || w[i] == '-') {
				if (i > a)
					parts++, all &= i - a == 1 || known(w + a, i - a);
				a = i + 1;
			}
		ok = parts > 1 && all;
	}
	slot[k].h = h, slot[k].ok = ok;
	return ok;
}

/* the next word from *i on: 1, its place in *a and *b. What's between spaces is looked at whole: addresses, file names,
   options and names with digits or underscores in them aren't words to check, nor are initials in capitals */
static int next_word(const char *s, int n, int *i, int *a, int *b)
{
	static int chunk_end, skip;
	static const char *of;
	int p = *i, len;
	if (p == 0 || of != s)
		of = s, chunk_end = 0, skip = 0;
	while (p < n) {
		unsigned cp = at(s, n, p, &len);
		if (p >= chunk_end) {
			if (cp <= ' ' || cp == 0xa0 || cp == 0x3000) {
				p += len;
				continue;
			}
			int e = p, l;
			unsigned c, was = 0;
			int address = 0;
			skip = cp == '$' || cp == '%' || cp == '\\' || cp == '@' || cp == '#' ||
			       ((cp == '-' || cp == '/') && p + 1 < n && s[p + 1] != ' ');
			for (; e < n && (c = at(s, n, e, &l)) > ' ' && c != 0xa0 && c != 0x3000 && !unspaced(c); e += l, was = c) {
				if (c < 0x80 && strchr(address ? "<>\"|" : "<>\"|()[]{}", (int)c))
					break;
				address |= c == ':' && e + 2 < n && s[e + 1] == '/' && s[e + 2] == '/';
				int after = e + l < n && letter(at(s, n, e + l, &(int){0}));
				skip |= c == '@' || c == '_' || c == '\\' || c == '~' || (c >= '0' && c <= '9' && (letter(was) || after)) ||
				        (c == '.' && letter(was) && after) || address;
			}
			chunk_end = e > p ? e : p + len;
		}
		if (skip) {
			p = chunk_end;
			continue;
		}
		if (!letter(cp) || mark(cp)) {
			p += len;
			continue;
		}
		*a = p;
		int upper = 0, lower = 0, run = 0, inner = 0, e = p;   /* (run: small letters since the last - or ') */
		while (p < chunk_end) {
			unsigned c = at(s, n, p, &len);
			if (letter(c)) {
				int up = iswupper((wint_t)c) != 0;
				inner |= up && run;   /* (camelCase) */
				upper += up, lower += !up && !mark(c), run += !up;
				p += len, e = p;
			} else if ((apostrophe(c) || c == '-') && p + len < chunk_end && letter(at(s, n, p + len, &(int){0}))) {
				run = 0;
				p += len;
			} else
				break;
		}
		*b = e, *i = p;
		if (inner || (upper > 1 && !lower) || e - *a >= SPELL_WORD)
			continue;
		return 1;
	}
	*i = n;
	return 0;
}

int spell_text(const char *s, int n, SpellSpan *out, int max)
{
	int k = 0, i = 0, a, b, len, scripts = 0;
	if (!ready)
		return 0;
	for (int d = 0; d < now.n; d++)
		scripts |= 1 << script_of(now.code[d]);
	while (k < max && next_word(s, n, &i, &a, &b))
		if ((scripts >> script(at(s, n, a, &len)) & 1) && len < b - a && !spell_ok(s + a, b - a))
			out[k++] = (SpellSpan){a, b - a};
	return k;
}

const char *spell_language_of(const char *s, int n)
{
	static char code[SPELL_LANGS][16];
	if (now.n < 2) {
		spell_chosen(code, SPELL_LANGS);
		return code[0];
	}
	int hits[SPELL_LANGS] = {0}, i = 0, a, b, best = 0;
	for (int w = 0; w < 200 && next_word(s, n, &i, &a, &b); w++)
		for (int d = 0; d < now.n; d++)
			hits[d] += en.check(now.dict[d], s + a, b - a) == 0;
	for (int d = 1; d < now.n; d++)
		if (hits[d] > hits[best])
			best = d;
	return now.code[best];
}

int spell_suggest(const char *w, int n, const char *lang, char out[][SPELL_WORD], int max)
{
	int k = 0, first = 0;
	for (int d = 0; lang && d < now.n; d++)
		if (!strcmp(now.code[d], lang))
			first = d;
	for (int j = 0; ready && j < now.n && k < max; j++) {   /* (the text's own language's first) */
		int d = j == 0 ? first : j <= first ? j - 1 : j;
		size_t count = 0;
		char **l = en.suggest(now.dict[d], w, n, &count);
		for (size_t i = 0; l && i < count && k < max; i++) {
			int had = strlen(l[i]) >= SPELL_WORD;
			for (int q = 0; q < k; q++)
				had |= !strcmp(out[q], l[i]);
			if (!had)
				strcpy(out[k++], l[i]);
		}
		if (l)
			en.free_list(now.dict[d], l);
	}
	return k;
}

static int put(char ***list, int *n, const char *w, int len)
{
	char **m = realloc(*list, sizeof *m * (size_t)(*n + 1));
	if (!m)
		return -1;
	*list = m;
	if (!(m[*n] = strndup(w, (size_t)len)))
		return -1;
	++*n;
	forget_verdicts();
	return 0;
}

void spell_ignore(const char *w, int n)
{
	if (n > 0 && n < SPELL_WORD && !listed(ignored, nignored, w, n))
		put(&ignored, &nignored, w, n);
}

int spell_add(const char *w, int n)
{
	if (n <= 0 || n >= SPELL_WORD)
		return -1;
	read_words();   /* (another program may have added some since) */
	if (listed(mine, nmine, w, n))
		return 0;
	int bad = put(&mine, &nmine, w, n) || spell_words_save(mine, nmine);
	seen.words = file_time(words_path);
	return bad;
}

/* ---------- the dictionaries there are ---------- */

typedef struct { SpellLang *out; int n, max; } Found;

/* "Portuguese (Brazil)": from the locale's own source, else its code */
static void describe(const char *code, char *out, size_t n)
{
	char path[128], line[256], lang[48] = "", terr[40] = "";
	snprintf(path, sizeof path, "/usr/share/i18n/locales/%s", code);
	FILE *f = strchr(code, '/') ? NULL : fopen(path, "r");
	for (int k = 0; f && k < 300 && fgets(line, sizeof line, f) && !(*lang && *terr); k++) {
		char *q = strchr(line, '"');
		if (q && !strncmp(line, "language", 8) && (line[8] == ' ' || line[8] == '\t'))
			snprintf(lang, sizeof lang, "%.*s", (int)strcspn(q + 1, "\""), q + 1);
		else if (q && !strncmp(line, "territory", 9) && (line[9] == ' ' || line[9] == '\t'))
			snprintf(terr, sizeof terr, "%.*s", (int)strcspn(q + 1, "\""), q + 1);
	}
	if (f)
		fclose(f);
	if (*lang && *terr)
		snprintf(out, n, "%s (%s)", lang, terr);
	else
		snprintf(out, n, "%s", *lang ? lang : code);
}

static void one_dict(const char *tag, const char *name, const char *desc, const char *file, void *arg)
{
	(void)name, (void)desc, (void)file;
	Found *f = arg;
	if (f->n == f->max || strlen(tag) >= sizeof f->out->code)
		return;
	for (int i = 0; i < f->n; i++)
		if (!strcmp(f->out[i].code, tag))
			return;
	SpellLang *l = &f->out[f->n++];
	strcpy(l->code, tag);
	describe(tag, l->name, sizeof l->name);
}

static int by_name(const void *a, const void *b)
{
	int c = i18n_collate(((const SpellLang *)a)->name, ((const SpellLang *)b)->name);
	return c ? c : strcmp(((const SpellLang *)a)->code, ((const SpellLang *)b)->code);
}

int spell_installed(SpellLang *out, int max)
{
	if (!enchant())
		return 0;
	Found f = {out, 0, max};
	void *b = en.init();
	if (!b)
		return 0;
	en.list(b, one_dict, &f);
	en.end(b);
	qsort(out, (size_t)f.n, sizeof *out, by_name);
	return f.n;
}
