/* Notepad's documents: a new one, a file opened in a tab (or found in the one it's in), and saving: where to, and what
 * the encoding chosen can't hold asked about first. */
#define _GNU_SOURCE
#include "win_internal.h"
#include "browse.h"
#include "config.h"
#include "i18n.h"
#include "recent.h"
#include "util.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* ---------- documents ---------- */

const char *doc_name(const Doc *d, char *buf, size_t n)
{
	if (*d->path)
		snprintf(buf, n, "%.250s", path_name(d->path));
	else if (d->number > 1)
		snprintf(buf, n, "%s %d", _("Untitled"), d->number);
	else
		snprintf(buf, n, "%s", _("Untitled"));
	return buf;
}

Doc *doc_new(void)
{
	Doc *d = calloc(1, sizeof *d);
	if (!d)
		return NULL;
	d->text = text_new();
	if (!d->text) {
		free(d);
		return NULL;
	}
	d->goal_x = -1;
	d->eol = EOL_LF;
	d->enc = ENC_UTF8;
	d->lang = LANG_TEXT;
	return d;
}

void doc_free(Doc *d)
{
	text_free(d->text);
	free(d->marks);
	free(d);
}

void doc_add(Win *w, Doc *d, int after_current)
{
	if (after_current && w->cur) {
		d->next = w->cur->next;
		w->cur->next = d;
		return;
	}
	Doc **p = &w->docs;
	while (*p)
		p = &(*p)->next;
	*p = d;
}

Doc *doc_untitled(Win *w)
{
	Doc *d = doc_new();
	if (!d)
		return NULL;
	int used = 0;   /* (the lowest number not in use, as Windows 11 numbers them) */
	for (int n = 1;; n++) {
		used = 0;
		for (Win *x = wins; x; x = x->next)
			for (Doc *o = x->docs; o; o = o->next)
				used |= !*o->path && o->number == n;
		if (!used) {
			d->number = n;
			break;
		}
	}
	doc_add(w, d, 1);
	return d;
}

/* ---------- opening and saving ---------- */

void error_box(const char *path, const char *why)
{
	char t[4400];
	snprintf(t, sizeof t, "%.4000s\n\n%.300s", path, why);
	ui_message(_("Notepad"), t);
}

void format_time_date(char *out, size_t n)
{
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	char clk[64], date[64];
	i18n_clock(clk, sizeof clk, &tm, 0);
	strftime(date, sizeof date, "%x", &tm);
	snprintf(out, n, "%s %s", clk, date);
}

/* a path as it is from anywhere, links followed (a new file's: made absolute here, where it was meant) */
void path_whole(const char *path, char out[PATH_MAX])
{
	char cwd[PATH_MAX];
	if (realpath(path, out))
		return;
	if (path[0] != '/' && getcwd(cwd, sizeof cwd))
		snprintf(out, PATH_MAX, "%.2000s/%.2000s", cwd, path);
	else
		snprintf(out, PATH_MAX, "%s", path);
}

void doc_show_new(Win *w, Doc *d)
{
	Doc *c = w->cur;
	doc_add(w, d, 1);
	if (c && !*c->path && !text_modified(c->text) && !text_len(c->text))   /* (the blank Untitled: replaced) */
		tab_close(w, c);
	doc_show(w, d);
}

/* a file in a tab: the one it's in already, else a new one (in place of an empty Untitled shown) */
void open_path(Win *w, const char *path)
{
	char real[PATH_MAX];
	path_whole(path, real);
	for (Win *x = wins; x; x = x->next)
		for (Doc *d = x->docs; d; d = d->next)
			if (!strcmp(d->path, real)) {
				doc_show(x, d);
				XRaiseWindow(ui_display(), x->uw->xwin);
				return;
			}
	Doc *d = doc_new();
	if (!d)
		return;
	char err[256];
	struct stat st;
	int existed = 1;
	if (stat(real, &st) != 0 && errno == ENOENT)   /* (a new file: made when saved) */
		existed = 0;
	else if (file_read(real, d->text, &d->enc, &d->eol, err, sizeof err)) {
		error_box(real, err);
		doc_free(d);
		return;
	}
	if (existed && text_len(d->text) >= 4 && text_at(d->text, 0) == '.' && text_at(d->text, 1) == 'L' &&
	    text_at(d->text, 2) == 'O' && text_at(d->text, 3) == 'G' &&
	    (text_len(d->text) == 4 || text_at(d->text, 4) == '\n')) {
		char ts[160], add[170];
		format_time_date(ts, sizeof ts);
		size_t end = text_len(d->text);
		int need_nl = end > 0 && text_at(d->text, end - 1) != '\n';
		int n = snprintf(add, sizeof add, "%s%s\n", need_nl ? "\n" : "", ts);
		if (n > 0) {
			text_replace(d->text, end, end, add, (size_t)n, 0);
			d->caret = d->anchor = text_len(d->text);
		}
	}
	snprintf(d->path, sizeof d->path, "%s", real);
	d->lang = lang_detect(real, d->text);
	if (existed)   /* (the taskbar's and the Start menu's recent files) */
		recent_note(real, "Notepad", "deskpad-notepad %f");
	doc_show_new(w, d);
}

Win *saving_win;
Doc *saving_doc;
void (*after_save)(int ok);

Doc *saved_doc;   /* (the one the callback of a save is about) */

int write_doc(Doc *d)
{
	char err[256];
	if (file_write(d->path, d->text, d->enc, d->eol, err, sizeof err)) {
		error_box(d->path, err);
		return -1;
	}
	text_saved(d->text);
	return 0;
}

static void write_now(Win *w, Doc *d, const char *path, int enc, void (*cb)(int ok))
{
	char old[sizeof d->path];
	int as = path != d->path, was = d->enc;
	if (as) {
		snprintf(old, sizeof old, "%s", d->path);
		snprintf(d->path, sizeof d->path, "%s", path);
		d->enc = enc;
	}
	int ok = write_doc(d) == 0;
	if (as && !ok) {
		snprintf(d->path, sizeof d->path, "%s", old);
		d->enc = was;
	} else if (as) {
		recent_note(d->path, "Notepad", "deskpad-notepad %f");
		if (!d->lang_chosen) {   /* (its language: by its new name) */
			d->lang = lang_detect(d->path, d->text);
			if (w->cur == d)
				view_recolor(w->view);
		}
		if (w->cur == d)
			dev_doc_shown(w->dev);
	}
	win_update(w);
	saved_doc = d;
	if (cb)
		cb(ok);
}

/* a save waiting to be told whether the characters its encoding hasn't may go */
struct Lossy lossy;

static void lossy_answered(int yes, void *arg)
{
	(void)arg;
	Doc *d = lossy.d;
	lossy.d = NULL;
	if (!d)
		return;
	if (yes) {
		d->lossy_ok = lossy.enc + 1;
		write_now(lossy.w, d, lossy.path, lossy.enc, lossy.cb);
	} else if (lossy.cb)
		lossy.cb(0);
}

static void write_to(Win *w, Doc *d, const char *path, int enc, void (*cb)(int ok))
{
	char what[64], t[600];
	if (d->lossy_ok == enc + 1 || !file_loses(d->text, enc, what, sizeof what)) {
		write_now(w, d, path, enc, cb);
		return;
	}
	if (lossy.d) {   /* (one question at a time) */
		if (cb)
			cb(0);
		return;
	}
	lossy.w = w, lossy.d = d, lossy.cb = cb, lossy.enc = enc;
	snprintf(lossy.path, sizeof lossy.path, "%s", path);
	snprintf(t, sizeof t, "%s\n    %s\n\n%s", _("Some of what's in this file can't be saved with it:"), what,
	         _("Save it without them?"));
	ui_confirm(enc_name(enc), t, "dialog-warning", NULL, NULL, lossy_answered, NULL);
}

static void saved_as(const char *path, int type)
{
	(void)type;
	Doc *d = saving_doc;
	Win *w = saving_win;
	void (*cb)(int) = after_save;
	after_save = NULL;
	if (d && w) {
		int enc = file_dialog_choice();   /* (the Encoding chosen under the type) */
		write_to(w, d, path, enc >= 0 && enc < NENC ? enc : d->enc, cb);
	} else if (cb)
		cb(0);
}

void np_documents(char *out, size_t n)
{
	if (!config_user_dir("DOCUMENTS", "Documents", out, n))
		snprintf(out, n, "%s", env_or("HOME", "/"));
}

static const char *const save_types[] = {N_("Text Documents (*.txt)"), N_("All Files (*.*)")};
static const char *const save_exts[] = {".txt", ""};

void doc_save_as(Win *w, Doc *d, void (*cb)(int ok))
{
	if (file_dialog_open()) {   /* (one already asks where to save, or what to open: that one first) */
		if (cb)
			cb(0);
		return;
	}
	saving_win = w, saving_doc = d, after_save = cb;
	char name[300], dir[PATH_MAX];
	doc_name(d, name, sizeof name);
	if (!*d->path) {
		strcat(name, ".txt");
		np_documents(dir, sizeof dir);
	} else
		snprintf(dir, sizeof dir, "%s", d->path);
	const char *types[2] = {_(save_types[0]), _(save_types[1])};
	int type = *d->path && !strstr(name, ".txt") ? 1 : 0;
	const char *encs[NENC];
	for (int i = 0; i < NENC; i++)
		encs[i] = enc_name(i);
	file_dialog_set_choice(_("Encoding:"), encs, NENC, d->enc);
	file_save_as(w->uw, dir, name, types, save_exts, 2, type, saved_as);
}

void doc_save(Win *w, Doc *d, void (*cb)(int ok))
{
	if (!*d->path) {
		doc_save_as(w, d, cb);
		return;
	}
	write_to(w, d, d->path, d->enc, cb);
}
