/* A document's file, as Sheet, Write and Show all treat it (filing.h). A question stays open while the document's worked
 * on, and another can be opened behind it: each remembers which document it was about, and how that was. */
#include "../../common/browse.h"
#include "../../common/clip.h"
#include "../../common/config.h"
#include "../../common/i18n.h"
#include "../../common/recent.h"
#include "filing.h"
#include "recover.h"
#include "tools.h"
#include "util.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const Filing *own;
static int which;                        /* (goes up with each document) */
static unsigned accepted;                /* (what's been said to be lost, and saved all the same) */
static long let_go;                      /* (the state it was said of that it needn't be saved, while what that was for is done) */
static long opening;                     /* (let_go, when a file to open was asked for: more can be done while it's looked for) */
static char to_open[PATH_MAX], left[PATH_MAX], left_of[PATH_MAX];
static unsigned left_lost, lost_now;

typedef struct { int of, kind; long state; void (*then)(void); char to[PATH_MAX]; } Asked;
static void ask(const char *t, Asked a, void (*answered)(int yes, void *arg))
{
	Asked *q = malloc(sizeof *q);
	if (!q)
		abort();
	*q = a, q->of = which, q->state = own->state();
	ui_confirm(_(own->title), t, "dialog-warning", _("Yes"), _("No"), answered, q);
}

void filing_start(const Filing *f) { own = f; }

void filing_opened(void)
{
	which++, accepted = 0;
	recover_done();
}

void filing_failed(const char *t, const char *path)
{
	char s[PATH_MAX + 200];
	snprintf(s, sizeof s, t, path);
	ui_message(_(own->title), s);
}

void filing_noted(void)
{
	char c[64];
	snprintf(c, sizeof c, "%s %%f", own->program);
	recent_note(own->path, own->title, c);
}

/* ---------- saved ---------- */

int filing_lost(unsigned lost, char *t, size_t size)
{
	int some = 0;
	size_t n = strlen(t);
	for (int i = 0; i < own->nlost; i++)
		if (lost & own->lost[i].bit && n < size)
			n += (size_t)snprintf(t + n, size - n, "\n    %s", _(own->lost[i].name)), some = 1;
	return some;
}

static void save_now(const char *to, int kind)
{
	if (own->save(to, kind) != 0) {
		filing_failed(_("%s couldn't be saved."), to);
		return;
	}
	accepted |= own->loses(kind);
	snprintf(own->path, PATH_MAX, "%s", to);
	*own->kind = kind;
	recover_done();
	filing_noted();
	own->saved();
}

static void save_answered(int yes, void *arg)
{
	Asked *q = arg;
	if (yes && q->of == which)
		save_now(q->to, q->kind);
	free(q);
}

void filing_save(const char *path, int kind)
{
	char t[2500];
	Asked q = {.kind = kind};
	snprintf(q.to, sizeof q.to, "%s", path);
	snprintf(t, sizeof t, "%s\n", _("Some of what's in this file can't be saved with it:"));
	if (!filing_lost(own->loses(kind) & ~accepted, t, sizeof t)) {
		save_now(q.to, kind);
		return;
	}
	size_t n = strlen(t);
	snprintf(t + n, sizeof t - n, "\n\n%s", _("Save it without them?"));
	ask(t, q, save_answered);
}

void filing_saved_as(const char *path, int kind)
{
	if (path && *path)
		filing_save(path, kind);
}

/* ---------- let go of, for another ---------- */

static void answered(int yes, void *arg)
{
	Asked q = *(Asked *)arg;
	free(arg);
	if (!yes || (own->typed && !own->typed()))
		return;
	if (q.of == which && q.state == own->state()) {
		let_go = q.state;
		q.then();
		let_go = 0;
	} else   /* (more was done meanwhile, or it's another document) */
		filing_unless_unsaved(q.then);
}

void filing_unless_unsaved(void (*then)(void))
{
	if (own->typed && !own->typed())
		return;
	if (own->state())
		ask(_("The document has changes that haven't been saved. Go on without saving them?"), (Asked){.then = then}, answered);
	else
		then();
}

static void open_it(void) { own->open(to_open); }
static void picked(const char *path)
{
	if (!path || !*path || (own->typed && !own->typed()))
		return;
	snprintf(to_open, sizeof to_open, "%s", path);
	if (opening && opening == own->state())
		open_it();
	else
		filing_unless_unsaved(open_it);
}

const char *filing_name(const char *path) { return *path ? path_name(path) : _("Untitled"); }

void filing_quit(UiWindow *win)
{
	recover_done();
	clip_keep();
	ui_close(win);
}

void filing_browse(UiWindow *win, const char *const *exts, const char *icon)
{
	char dir[PATH_MAX];
	works_place(own->path, dir, sizeof dir);
	opening = let_go;
	file_browse(win, dir, exts, icon, picked);
}

/* ---------- a copy of what's unsaved, for if we're cut off ---------- */

static int keep_copy(const char *to) { return own->save(to, own->copy_as ? own->copy_as() : own->copy_kind); }
static long copied(void)
{
	lost_now = own->lacks();
	return own->state();
}

static void open_left(void)
{
	if (own->left(left, left_of, left_lost) != 0)   /* (kept, all the same: it's all there is of it) */
		filing_failed(_("%s couldn't be opened."), left);
	else
		recover_opened(left);
}

static void look_left(void);
static void left_answer(int yes, void *arg)
{
	(void)arg;
	if (yes)
		filing_unless_unsaved(open_left);
	else
		recover_drop(left), look_left();   /* (another, perhaps) */
}

static void look_left(void)
{
	char t[PATH_MAX + 200];
	if (!recover_look(left, sizeof left, left_of, sizeof left_of, &left_lost))
		return;
	snprintf(t, sizeof t, _(own->cut_off), filing_name(left_of));
	ui_confirm(_(own->title), t, "dialog-question", _("Yes"), _("No"), left_answer, NULL);
}

void filing_copies(int look)
{
	const char *dash = strchr(own->program, '-');
	recover_start(dash ? dash + 1 : own->program, own->copy_ext, keep_copy, copied, own->path, &lost_now);
	if (look)
		look_left();
}

/* ---------- a file of settings ---------- */

void settings_write(const char *file, const Setting *s, int n)
{
	char p[PATH_MAX];
	Saving f;
	config_path(p, sizeof p, file);
	if (save_open(&f, p) != 0)
		return;
	for (int i = 0; i < n; i++)
		fprintf(f.f, s[i].hex ? "%s=%06x\n" : "%s=%d\n", s[i].key, (unsigned)*s[i].v);
	save_close(&f);
}

void settings_read(const char *file, const Setting *s, int n)
{
	char p[PATH_MAX], l[100];
	int v;
	unsigned c;
	config_path(p, sizeof p, file);
	FILE *f = fopen(p, "re");
	while (f && fgets(l, sizeof l, f))
		for (int i = 0; i < n; i++) {
			size_t k = strlen(s[i].key);
			if (strncmp(l, s[i].key, k) || l[k] != '=')
				continue;
			if (s[i].hex && sscanf(l + k + 1, "%x", &c) == 1)
				*s[i].v = (int)(c & 0xffffff);
			else if (!s[i].hex && sscanf(l + k + 1, "%d", &v) == 1)
				*s[i].v = v < s[i].lo || v > s[i].hi ? s[i].other : v;
		}
	if (f)
		fclose(f);
}
