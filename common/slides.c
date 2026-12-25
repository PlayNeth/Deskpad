/* The desktop's slide show: its settings, its list, and the order its pictures come in. */
#include "slides.h"

#include <X11/Xatom.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void list_path(char *out, size_t n) { config_path(out, n, "slideshow.list"); }

int slides_add(Slides *s, const char *path, int in)
{
	if (path[0] != '/' || strlen(path) >= PATH_MAX || strpbrk(path, "\r\n"))
		return -1;
	for (int i = 0; i < s->n; i++)
		if (!strcmp(s->path[i], path))
			return i;
	if (s->n >= SLIDES_MAX)
		return -1;
	if (s->n == s->cap) {
		int cap = s->cap ? s->cap * 2 : 32;
		char **p = realloc(s->path, (size_t)cap * sizeof *p);
		if (p)
			s->path = p;
		char *t = p ? realloc(s->in, (size_t)cap) : NULL;
		if (!t)
			return -1;
		s->in = t, s->cap = cap;
	}
	if (!(s->path[s->n] = strdup(path)))
		return -1;
	s->in[s->n] = (char)!!in;
	return s->n++;
}

void slides_remove(Slides *s, int i)
{
	if (i < 0 || i >= s->n)
		return;
	free(s->path[i]);
	s->n--;
	memmove(s->path + i, s->path + i + 1, (size_t)(s->n - i) * sizeof *s->path);
	memmove(s->in + i, s->in + i + 1, (size_t)(s->n - i));
}

void slides_free(Slides *s)
{
	for (int i = 0; i < s->n; i++)
		free(s->path[i]);
	free(s->path);
	free(s->in);
	memset(s, 0, sizeof *s);
}

void slides_load(Slides *s, const Config *c)
{
	memset(s, 0, sizeof *s);
	s->on = config_bool(c, "slideshow", "on", 0);
	s->every = config_int(c, "slideshow", "every", SLIDES_EVERY);
	s->shuffle = config_bool(c, "slideshow", "shuffle", 0);
	if (s->every < SLIDES_LEAST)
		s->every = s->every > 0 ? SLIDES_LEAST : SLIDES_EVERY;
	char path[1024];
	list_path(path, sizeof path);
	char *text = config_read_text(path, 4 << 20);
	if (!text)
		return;
	s->listed = 1;
	for (char *save = NULL, *l = strtok_r(text, "\r\n", &save); l; l = strtok_r(NULL, "\r\n", &save))
		slides_add(s, l + (*l == '#'), *l != '#');
	free(text);
}

int slides_shown(const Slides *s)
{
	int n = 0;
	for (int i = 0; i < s->n; i++)
		n += s->in[i];
	return n;
}

void slides_set(const Slides *s, Config *c)
{
	config_set_bool(c, "slideshow", "on", s->on);
	config_set_int(c, "slideshow", "every", s->every);
	config_set_bool(c, "slideshow", "shuffle", s->shuffle);
}

int slides_save_list(const Slides *s)
{
	char path[1024], **line = calloc((size_t)s->n + 1, sizeof *line);
	int bad = !line;
	for (int i = 0; !bad && i < s->n; i++) {
		size_t len = strlen(s->path[i]) + 2;
		if ((line[i] = malloc(len)))
			snprintf(line[i], len, "%s%s", s->in[i] ? "" : "#", s->path[i]);
		else
			bad = 1;
	}
	list_path(path, sizeof path);
	bad = bad || config_save_lines(path, line, s->n) != 0;
	for (int i = 0; line && i < s->n; i++)
		free(line[i]);
	free(line);
	return bad ? -1 : 0;
}

/* ---------- set from elsewhere: Explorer, Paint ---------- */

static Config *settings(char *path, size_t n)
{
	config_path(path, n, "deskpad.conf");
	return config_load(path);
}

int wallpaper_set(const char *path, const char *fit)
{
	char conf[1024];
	if (path[0] != '/' || strpbrk(path, "\r\n"))   /* (it's kept on a line) */
		return -1;
	Config *c = settings(conf, sizeof conf);
	config_set(c, "desktop", "wallpaper", path);
	if (fit || !strcmp(config_get(c, "desktop", "fit", ""), "tile"))   /* (a photo over and over: a tile was there before it) */
		config_set(c, "desktop", "fit", fit ? fit : "fill");
	config_set_bool(c, "slideshow", "on", 0);   /* (this one, and it stays) */
	int bad = config_save(c, conf);
	config_free(c);
	return bad ? -1 : 0;
}

int slides_put(char *const *paths, int n, int *on)
{
	char conf[1024];
	Config *c = settings(conf, sizeof conf);
	Slides s;
	slides_load(&s, c);
	int bad = 0;
	for (int i = 0; i < n; i++) {
		int at = slides_add(&s, paths[i], 1);
		if (at < 0)
			bad = 1;
		else
			s.in[at] = 1;   /* (listed already, but not shown) */
	}
	bad |= slides_save_list(&s) != 0;
	*on = s.on;
	if (!s.on && slides_shown(&s) > 1) {
		*on = 1;
		config_set_bool(c, "slideshow", "on", 1);   /* (and nothing else: what isn't said there stays as it comes) */
		bad |= config_save(c, conf) != 0;
	}
	slides_free(&s);
	config_free(c);
	return bad ? -1 : 0;
}

/* ---------- the order ---------- */

static unsigned rnd(unsigned *x)   /* (xorshift: the same order from the same seed, wherever it's worked out) */
{
	*x ^= *x << 13, *x ^= *x >> 17, *x ^= *x << 5;
	return *x;
}

/* which of the list's are shown, in the order they come: how many */
static int order_of(const Slides *s, unsigned seed, int *at)
{
	int n = 0;
	for (int i = 0; i < s->n; i++)
		if (s->in[i])
			at[n++] = i;
	for (int i = n - 1; s->shuffle && i > 0; i--) {
		int k = (int)(rnd(&seed) % (unsigned)(i + 1)), t = at[i];
		at[i] = at[k], at[k] = t;
	}
	return n;
}

static const char *there(const char *path) { return access(path, R_OK) == 0 ? path : NULL; }

const char *slides_next(const Slides *s, const char *now, unsigned *seed)
{
	int *at = malloc(((size_t)s->n + 1) * sizeof *at);
	if (!at)
		return NULL;
	if (!*seed)
		*seed = 1;   /* (0 would only ever give 0) */
	int n = order_of(s, *seed, at), k = -1;
	const char *next = NULL;
	for (int i = 0; i < n; i++)
		if (!strcmp(s->path[at[i]], now))
			k = i;
	for (int i = k + 1; i < n && !next; i++)
		next = there(s->path[at[i]]);
	/* (from the beginning; shuffled, in another order, and one that doesn't begin with the last one's end) */
	for (int t = 0; !next && t < (s->shuffle ? 64 : 1); t++) {
		if (s->shuffle)
			rnd(seed), n = order_of(s, *seed, at);
		for (int i = 0; i < n && !next; i++)
			next = there(s->path[at[i]]);
		if (!next)
			break;
		if (!strcmp(next, now))
			next = NULL;
	}
	free(at);
	return next;
}

/* ---------- the one that's there ---------- */

int slides_current(Display *d, char *out, size_t n)
{
	Atom type;
	int fmt, there = 0;
	unsigned long got, more;
	unsigned char *data = NULL;
	*out = 0;
	if (XGetWindowProperty(d, DefaultRootWindow(d), XInternAtom(d, "_DESKPAD_WALLPAPER", False), 0, PATH_MAX / 4, False, XInternAtom(d, "UTF8_STRING", False), &type, &fmt, &got,
	                       &more, &data) == Success && type != None && fmt == 8 && !more)
		snprintf(out, n, "%s", data ? (char *)data : ""), there = 1;
	if (data)
		XFree(data);
	return there;
}

void slides_say(Display *d, const char *path)
{
	XChangeProperty(d, DefaultRootWindow(d), XInternAtom(d, "_DESKPAD_WALLPAPER", False), XInternAtom(d, "UTF8_STRING", False), 8, PropModeReplace, (const unsigned char *)path,
	                (int)strlen(path));
}
