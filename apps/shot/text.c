/* Copy Text from Screen (deskpad-screenshot --text, and the editor's Copy Text): the text in a part of the screen, a
 * picture's or a video's as well as a window's, read by the tesseract program and put on the clipboard. It's run in the
 * background, for so long at the most, and gives way when text is asked for again. The picture and what's read of it are in
 * files without a name, in the session's own folder: nothing of the screen is left behind, whatever happens. */
#define _GNU_SOURCE
#include "shot.h"
#include "clip.h"
#include "config.h"
#include "i18n.h"
#include "imgio.h"
#include "job.h"
#include "notice.h"
#include "one.h"
#include "ui.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SCALE 3                 /* (letters 11 pixels tall read as those of a page do) */
#define MAX_PIXELS 20e6         /* (a whole screen's grown less: its time goes by them) */
#define MARGIN 16               /* (letters at the very edge are missed) */
#define DPI 96
#define LONG_MS 2500            /* (said that it's at it) */
#define LIMIT_MS 120000         /* (a large screen full of small text takes most of a minute on a slow computer) */
#define MOST (1 << 20)          /* (of text) */

/* the languages' names, as tesseract has them: the longest that fits a locale's */
static const struct { const char *locale, *name; } names[] = {
    {"en", "eng"}, {"pt", "por"}, {"es", "spa"}, {"fr", "fra"}, {"de", "deu"}, {"it", "ita"}, {"ru", "rus"},
    {"pl", "pol"}, {"ja", "jpn"}, {"zh_TW", "chi_tra"}, {"zh_HK", "chi_tra"}, {"zh_MO", "chi_tra"}, {"zh", "chi_sim"},
    {"ar", "ara"}, {"ko", "kor"}, {"uk", "ukr"}, {"be", "bel"}, {"bg", "bul"}, {"ca", "cat"}, {"cs", "ces"},
    {"da", "dan"}, {"el", "ell"}, {"et", "est"}, {"fa", "fas"}, {"fi", "fin"}, {"gl", "glg"}, {"he", "heb"},
    {"hi", "hin"}, {"hr", "hrv"}, {"hu", "hun"}, {"id", "ind"}, {"lt", "lit"}, {"lv", "lav"}, {"nb", "nor"},
    {"nl", "nld"}, {"nn", "nor"}, {"no", "nor"}, {"ro", "ron"}, {"sk", "slk"}, {"sl", "slv"}, {"sr", "srp"},
    {"sv", "swe"}, {"th", "tha"}, {"tr", "tur"}, {"vi", "vie"}};

static const char *language_name(void)
{
	const char *l = i18n_language(), *name = "eng";
	size_t most = 0;
	for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
		size_t n = strlen(names[i].locale);
		if (n > most && !strncmp(l, names[i].locale, n) && (!l[n] || strchr("_.@", l[n])))
			most = n, name = names[i].name;
	}
	return name;
}

/* ---------- what there is to read with ---------- */

static char langs[64], lacking[40];   /* (what it's to read, "por+eng"; the package for the interface's language: it isn't there) */
static Job *asked;
static char *said;

static void listed(int ok, const char *out, void *arg)
{
	(void)ok, (void)arg;
	asked = NULL;
	free(said);
	said = strdup(out);
}

static char **words(const char *const v[], int n)   /* (a command job_run can have) */
{
	char **argv = calloc((size_t)n + 1, sizeof *argv);
	for (int i = 0; argv && i < n; i++)
		if (!(argv[i] = strdup(v[i]))) {
			argv_free(argv);
			return NULL;
		}
	return argv;
}

static void use(const char *name, size_t n)
{
	size_t k = strlen(langs);
	if (k + n + 2 < sizeof langs)
		snprintf(langs + k, sizeof langs - k, "%s%.*s", k ? "+" : "", (int)n, name);
}

/* the languages it has, one a line under a heading: the interface's and English; with neither, three of the others. How many */
static int choose(const char *list, const char *mine)
{
	const char *const want[] = {mine, strcmp(mine, "eng") ? "eng" : NULL, NULL};
	int used = 0;
	*langs = 0;
	for (int k = 0; k < 3; k++) {
		if (k < 2 ? !want[k] : used)
			continue;
		for (const char *p = list, *e; p && *p; p = *e ? e + 1 : NULL) {
			e = p + strcspn(p, "\n");
			size_t n = strcspn(p, "\r\n");
			int word = n > 2 && n < 12 && strspn(p, "abcdefghijklmnopqrstuvwxyz_") == n;
			/* (how the page lies and sums aren't languages, nor is text set downwards one of the screen's) */
			int other = word && !memmem(p, n, "_vert", 5) && strncmp(p, "osd", 3) && strncmp(p, "equ", 3);
			if (word && (k < 2 ? strlen(want[k]) == n && !strncmp(p, want[k], n) : other && used < 3))
				use(p, n), used++;
		}
	}
	return used;
}

/* ready to read (0), or why not, in words */
int text_ready(char *why, size_t n)
{
	const char *mine = language_name();
	int english = !strcmp(mine, "eng"), there = config_in_path("tesseract");
	snprintf(lacking, sizeof lacking, "tesseract-data-%s", mine);
	if (there) {
		const char *const v[] = {"tesseract", "--list-langs"};
		if (!asked)
			asked = job_run(words(v, 2), NULL, NULL, 1, NULL, listed, NULL);
		job_wait(&asked, 5000);
		if (asked || !said) {
			job_cancel(asked);
			snprintf(why, n, "%s", _("The text couldn't be read."));
			return -1;
		}
		if (choose(said, mine)) {
			if (!strncmp(langs, mine, strlen(mine)))
				*lacking = 0;
			return 0;
		}
	}
	char pkgs[200];
	snprintf(pkgs, sizeof pkgs, "%s%s%s%s%s", there ? "" : "tesseract", there ? "" : i18n_list_sep(), lacking, english ? "" : i18n_list_sep(),
	         english ? "" : "tesseract-data-eng");
	snprintf(why, n, there ? _("tesseract has no language's data, so it can't read text.\nPackages to install: %s")
	                       : _("Copying text from the screen needs tesseract, which isn't installed.\nPackages to install: %s"), pkgs);
	return -1;
}

/* ---------- the picture it's given ---------- */

/* a file of the session's own that has no name any more: gone when the last who has it open is */
static FILE *nameless(void)
{
	const char *dir = getenv("XDG_RUNTIME_DIR");
	char path[PATH_MAX];
	snprintf(path, sizeof path, "%s/deskpad-text-XXXXXX", dir && *dir ? dir : "/tmp");
	int fd = mkstemp(path);
	if (fd < 0)
		return NULL;
	unlink(path);
	FILE *f = fdopen(fd, "w+");
	if (!f)
		close(fd);
	return f;
}

/* in gray, dark on light, its letters as large as those of a page, with a margin round it (a PGM): its dots an inch, 0 when
   it couldn't be made */
static int picture(const Image *im, FILE *f)
{
	size_t n = (size_t)im->w * (size_t)im->h, counts[256] = {0}, seen = 0;
	Image gray, big = {0};
	if (img_alloc(&gray, im->w, im->h))
		return 0;
	double sum = 0;
	for (size_t i = 0; i < n; i++) {
		uint32_t p = im->px[i], v = ((p >> 16 & 255) * 77 + (p >> 8 & 255) * 150 + (p & 255) * 29) >> 8;
		gray.px[i] = v, counts[v]++, sum += v;
	}
	/* (most of it is what's written on: when the rest, the letters, makes it lighter, they're light on dark) */
	uint32_t ground = 0, turn = 0;
	while (ground < 255 && (seen += counts[ground]) * 2 < n)
		ground++;
	if (sum > (double)ground * (double)n)
		turn = 255, ground = 255 - ground;
	for (size_t i = 0; i < n; i++)
		gray.px[i] = 0xff000000u | (gray.px[i] ^ turn) * 0x10101u;
	double k = fmax(1, fmin(SCALE, sqrt(MAX_PIXELS / (double)n)));
	k = fmin(k, 30000.0 / (im->w > im->h ? im->w : im->h));   /* (it reads none wider than 32767) */
	int bad = imgio_scale(&big, &gray, (int)lround(im->w * k), (int)lround(im->h * k), 1);
	img_free(&gray);
	if (bad)
		return 0;
	int w = big.w + 2 * MARGIN;
	unsigned char *row = malloc((size_t)w);
	if (row)
		fprintf(f, "P5\n%d %d\n255\n", w, big.h + 2 * MARGIN);
	for (int y = -MARGIN; row && y < big.h + MARGIN; y++) {
		memset(row, (int)ground, (size_t)w);
		for (int x = 0; y >= 0 && y < big.h && x < big.w; x++)
			row[MARGIN + x] = big.px[(size_t)y * (size_t)big.w + (size_t)x] & 255;
		fwrite(row, 1, (size_t)w, f);
	}
	bad = !row || fflush(f) || ferror(f);
	free(row);
	img_free(&big);
	return bad ? 0 : (int)lround(DPI * k);
}

/* ---------- reading it ---------- */

typedef struct {
	Job *job;
	FILE *out;
	UiWindow *open;   /* (never shown: the program goes on while there's one, though its own may be closed) */
} Reading;
static Reading *now;

static void say(const char *title, const char *body)
{
	notice(_("Screenshot"), "deskpad-copytext", title, body, 5000);
}

/* its spaces at the lines' ends, empty lines at the top and at the bottom and all but one between two lines taken out, and
   the form feed each page ends with */
static void tidy(char *s)
{
	char *o = s;
	int empty = 0;
	for (char *p = s, *next; *p; p = next) {
		size_t n = strcspn(p, "\n");
		next = p + n + (p[n] == '\n');
		size_t k = 0;
		for (size_t i = 0; i < n; i++)
			if (p[i] != '\f' && p[i] != '\r')
				p[k++] = p[i];
		while (k && (p[k - 1] == ' ' || p[k - 1] == '\t'))
			k--;
		if (!k) {
			empty = 1;
			continue;
		}
		if (o > s) {
			*o++ = '\n';
			if (empty)
				*o++ = '\n';
		}
		empty = 0;
		memmove(o, p, k);
		o += k;
	}
	*o = 0;
}

/* how it begins, for a balloon: some lines of it, what's markup there written as text */
static void beginning(const char *s, char *out, size_t n)
{
	size_t o = 0, taken = 0;
	int lines = 0;
	const char *p = s;
	for (; *p && lines < 4 && o + 12 < n; p++) {
		if (*p == '\n') {
			if (p[1] == '\n')
				continue;
			lines++;
		} else if (++taken > 160 && ((unsigned char)*p & 0xc0) != 0x80)   /* (no character cut in two) */
			break;
		const char *as = *p == '&' ? "&amp;" : *p == '<' ? "&lt;" : *p == '>' ? "&gt;" : NULL;
		if (as)
			o += (size_t)snprintf(out + o, n - o, "%s", as);
		else
			out[o++] = *p;
	}
	while (o && out[o - 1] == '\n')
		o--;
	snprintf(out + o, n - o, "%s", *p ? "..." : "");
}

static void slow(void *arg);
static void late(void *arg);

static void over(Reading *r)
{
	now = NULL;
	ui_timer_cancel(slow, r), ui_timer_cancel(late, r);
	fclose(r->out);
	r->out = NULL;
	ui_close(r->open);
}

void text_stop(void)
{
	Reading *r = now;
	if (r) {
		over(r);
		job_cancel(r->job);   /* (done() is still to come, for one that isn't the one any more) */
	}
}

static void slow(void *arg)
{
	(void)arg;
	say(_("Reading the text..."), _("It'll be on the clipboard when it's done."));
}

static void late(void *arg)
{
	(void)arg;
	text_stop();
	say(_("The text couldn't be read"), _("It took too long. Choose a smaller area."));
}

static void done(int ok, const char *out, void *arg)
{
	Reading *r = arg;
	if (r != now) {
		free(r);
		return;
	}
	char *s = ok ? calloc(1, MOST + 1) : NULL, body[1200];
	if (s) {
		rewind(r->out);
		size_t n = fread(s, 1, MOST, r->out);
		if (n == MOST)   /* (cut short: at the end of a line, not in the middle of a character) */
			while (n && s[n - 1] != '\n')
				n--;
		s[n] = 0;
		tidy(s);
	}
	over(r);
	free(r);
	if (s && *s) {
		clip_set_text(s);
		beginning(s, body, 900);
		if (*lacking) {
			size_t k = strlen(body);
			body[k++] = '\n';
			snprintf(body + k, sizeof body - k, _("For text in your language, install %s."), lacking);
		}
		say(_("Text copied"), body);
	} else if (s)
		say(_("No text found"), _("There's nothing that could be read in that area."));
	else {   /* (what it said last) */
		size_t n = strlen(out);
		while (n && (unsigned char)out[n - 1] <= ' ')
			n--;
		size_t from = n;
		while (from && out[from - 1] != '\n' && n - from < 200)
			from--;
		char last[204];
		snprintf(last, sizeof last, "%.*s", (int)(n - from), out + from);
		beginning(last, body, sizeof body);
		say(_("The text couldn't be read"), body);
	}
	free(s);
}

void text_read(const Image *im)
{
	one_instead("_DESKPAD_COPY_TEXT", text_stop);
	text_stop();
	if (im->w < 6 || im->h < 6) {
		say(_("No text found"), _("There's nothing that could be read in that area."));
		return;
	}
	Reading *r = calloc(1, sizeof *r);
	FILE *in = nameless();
	int dpi = in ? picture(im, in) : 0;
	if (r && dpi) {
		r->out = nameless();
		r->open = r->out ? ui_window(_("Copy Text from Screen"), 100, 40, 1) : NULL;
	}
	if (r && r->open) {
		char from[40], to[40], dots[16];
		snprintf(from, sizeof from, "/proc/self/fd/%d", fileno(in));
		snprintf(to, sizeof to, "/proc/self/fd/%d", fileno(r->out));
		snprintf(dots, sizeof dots, "%d", dpi);
		const char *const v[] = {"tesseract", from, "stdout", "--dpi", dots, "-l", langs};
		r->job = job_run(words(v, 7), NULL, to, 0, NULL, done, r);
	}
	if (in)
		fclose(in);   /* (it has its own by now) */
	if (r && r->job) {
		now = r;
		ui_timer(LONG_MS, slow, r);
		ui_timer(LIMIT_MS, late, r);
		return;
	}
	if (r && r->open)
		ui_close(r->open);
	if (r && r->out)
		fclose(r->out);
	free(r);
	say(_("The text couldn't be read"), "");
}
