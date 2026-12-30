/* The copying and moving box (Windows 2000's: a page flying from folder to folder, the bar, the time left), for
 * Explorer's windows and the desktop: shown when a copy takes more than a moment. */
#define _GNU_SOURCE
#include "explorer.h"
#include "transfer.h"
#include "util.h"
#include "i18n.h"

#include <limits.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <stdio.h>
#include <string.h>


static UiWindow *prog;
static Widget *prog_name, *prog_from, *prog_bar, *prog_left;
static int prog_move, prog_anim, prog_was_cut, prog_cancelled;
static long long prog_done, prog_total;
static long prog_started;
static unsigned long prog_clip;   /* (what was on the clipboard then) */
static char prog_title[64];
static void (*prog_after)(int ok);

static void draw_prog_anim(Widget *wd, Surface *s)
{
	transfer_fly(wd, s, prog_anim, "folder", "folder", prog_move ? "application-octet-stream" : "text-x-generic");
}

static void draw_prog_bar(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_THIN_IN);
	int inner = wd->w - 4, done = prog_total > 0 ? (int)((double)prog_done / (double)prog_total * inner) : 0;
	if (done > inner)
		done = inner;
	for (int x = 0; x + 6 <= done; x += 8)   /* (Windows 2000's blocks) */
		fill(s->pm, wd->x + 2 + x, wd->y + 2, 6, wd->h - 4, C_SELECT);
}

static void prog_tick(void *arg)
{
	(void)arg;
	if (!prog)
		return;
	prog_anim++;
	ui_damage(prog->data);
	ui_timer(90, prog_tick, NULL);
}

static void prog_cancel(Widget *wd)
{
	(void)wd;
	prog_cancelled = 1;
	fs_cancel();
	ui_set_text(prog_left, _("Cancelling..."));
	ui_damage(prog_left);
}

static void prog_closed(UiWindow *uw)
{
	(void)uw;
	prog_cancelled = 1;
	fs_cancel();   /* (closing it stops the copy, as Cancel does) */
}

static void prog_gone(UiWindow *uw)
{
	(void)uw;
	prog = NULL;
	ui_timer_cancel(prog_tick, NULL);
}

static void prog_open(void *arg)   /* (only for copies that take a while: after a moment) */
{
	(void)arg;
	if (prog || !fs_busy())
		return;
	prog = ui_window(prog_title, 380, 168, 1);
	if (!prog)
		return;
	prog->on_close = prog_closed;
	prog->on_destroy = prog_gone;
	Widget *anim = ui_add(prog, UI_CUSTOM, 20, 12, 260, 40, "");
	anim->draw = draw_prog_anim;
	prog->data = anim;
	prog_name = ui_add(prog, UI_LABEL, 20, 58, 340, 16, "");
	prog_from = ui_add(prog, UI_LABEL, 20, 76, 340, 16, "");
	prog_name->clip = prog_from->clip = 1;   /* (a long name ends in "...": there's one line for each) */
	prog_bar = ui_add(prog, UI_CUSTOM, 20, 98, 340, 16, "");
	prog_bar->draw = draw_prog_bar;
	prog_left = ui_add(prog, UI_LABEL, 20, 120, 250, 16, "");
	Widget *cancel = ui_add(prog, UI_BUTTON, 285, 132, 75, 23, _("Cancel"));
	cancel->is_cancel = cancel->is_default = 1;
	cancel->on_change = prog_cancel;
	prog->focus = cancel;
	ui_show(prog);
	ui_timer(90, prog_tick, NULL);
}

static char prog_from_text[PATH_MAX + 64];

static void transfer_progress(void *arg, long long done, long long total, const char *name)
{
	(void)arg;
	prog_done = done;
	prog_total = total;
	if (!prog)
		return;
	ui_set_text(prog_name, name);
	ui_set_text(prog_from, prog_from_text);
	char t[96];
	transfer_left(t, sizeof t, done, total, now_ms() - prog_started);
	ui_set_text(prog_left, t);
	ui_damage(prog_name);
	ui_damage(prog_from);
	ui_damage(prog_bar);
	ui_damage(prog_left);
}

static void transfer_done(int ok, void *arg)
{
	(void)arg;
	ui_timer_cancel(prog_open, NULL);
	if (prog)
		ui_close(prog);
	if (ok && prog_was_cut && xsel_clip_mark() == prog_clip)   /* (cut and pasted: moved; nothing's left there to paste) */
		xsel_clip_set(NULL, 0, 0);
	if (!ok && !prog_cancelled)
		ui_message(_("Explorer"), _("Some of the files couldn't be copied or moved."));
	if (prog_after)
		prog_after(ok || prog_cancelled);
}

static int xfer_go(char **paths, int n, const char *dir, int move, int was_cut, const unsigned char *acts,
                   void (*after)(int ok))
{
	prog_move = move;
	prog_was_cut = was_cut;
	prog_clip = xsel_clip_mark();
	prog_cancelled = 0;
	prog_done = prog_total = 0;
	prog_started = now_ms();
	prog_after = after;
	snprintf(prog_title, sizeof prog_title, move ? _("Moving...") : _("Copying..."));
	const char *from = strrchr(paths[0], '/'), *to = strrchr(dir, '/');
	char fdir[PATH_MAX];
	snprintf(fdir, sizeof fdir, "%.*s", from ? (int)(from - paths[0]) : 0, paths[0]);
	const char *fname = strrchr(fdir, '/');
	snprintf(prog_from_text, sizeof prog_from_text, _("From '%s' to '%s'"), fname && fname[1] ? fname + 1 : "/",
	         to && to[1] ? to + 1 : "/");
	if (fs_transfer(paths, n, dir, move, acts, transfer_done, transfer_progress, NULL) != 0)
		return -1;
	if (fs_busy())
		ui_timer(600, prog_open, NULL);
	return 0;
}

/* ---------- one of the same name there already: what's to be done, asked (Windows' Confirm File Replace) ---------- */

static struct {
	char **paths;
	int n, move, was_cut;
	char dir[PATH_MAX];
	void (*after)(int ok);
	unsigned char *acts;    /* (XF_*, for each) */
	int *conf, nconf, at;   /* (the ones with a namesake, and the one being asked about) */
} ask;
static UiWindow *ask_win;
static Widget *ask_all;
static struct stat ask_old, ask_new;   /* (the one there, the one coming: for their pictures) */

static void ask_free(void)
{
	for (int i = 0; i < ask.n; i++)
		free(ask.paths[i]);
	free(ask.paths);
	free(ask.acts);
	free(ask.conf);
	memset(&ask, 0, sizeof ask);
}

static void ask_next(void);

static void ask_answer(int act)
{
	int all = ask_all && ask_all->value;
	ask.acts[ask.conf[ask.at]] = (unsigned char)act;
	if (all)   /* (the same for the rest) */
		for (int k = ask.at + 1; k < ask.nconf; k++)
			ask.acts[ask.conf[k]] = (unsigned char)act;
	ask.at = all ? ask.nconf : ask.at + 1;
	UiWindow *w = ask_win;
	ask_win = NULL;
	ui_close(w);
	ask_next();
}

static void ask_replace(Widget *wd) { (void)wd; ask_answer(XF_REPLACE); }
static void ask_rename(Widget *wd) { (void)wd; ask_answer(XF_KEEP); }
static void ask_skip(Widget *wd) { (void)wd; ask_answer(XF_SKIP); }

static void ask_cancel(Widget *wd)
{
	(void)wd;
	void (*after)(int) = ask.after;
	ask_free();
	if (ask_win) {
		UiWindow *w = ask_win;
		ask_win = NULL;
		ui_close(w);
	}
	if (after)
		after(1);   /* (nothing done: the folder as it is) */
}

static void ask_closed(UiWindow *uw)
{
	(void)uw;
	ask_cancel(NULL);
}

static void draw_kind(Widget *wd, Surface *s, const struct stat *st)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
	icons_show(s, S_ISDIR(st->st_mode) ? "folder" : "application-octet-stream", wd->x, wd->y, 32);
}

static void draw_old(Widget *wd, Surface *s) { draw_kind(wd, s, &ask_old); }
static void draw_new(Widget *wd, Surface *s) { draw_kind(wd, s, &ask_new); }

/* "12 KB, modified on 06/12/2026 21:00" (a folder: when it was changed) */
static void about(const struct stat *st, char *out, size_t n)
{
	char size[64], when[64];
	i18n_when(st->st_mtime, when, sizeof when);
	if (S_ISDIR(st->st_mode))
		snprintf(out, n, _("Modified on %s"), when);
	else {
		fs_size_text(st->st_size, size, sizeof size);
		snprintf(out, n, _("%s, modified on %s"), size, when);
	}
}

static void ask_next(void)
{
	if (ask.at >= ask.nconf) {   /* (all answered: on with it) */
		int k = 0;
		for (int i = 0; i < ask.n; i++)
			k += ask.acts[i] != XF_SKIP;
		void (*after)(int) = ask.after;
		if (k && xfer_go(ask.paths, ask.n, ask.dir, ask.move, ask.was_cut, ask.acts, ask.after) != 0) {
			ui_message(_("Explorer"), _("The files couldn't be copied or moved."));
			after = NULL;
		} else if (!k)
			after = ask.after;   /* (all skipped: nothing to do) */
		else
			after = NULL;
		ask_free();
		if (after)
			after(1);
		return;
	}
	const char *path = ask.paths[ask.conf[ask.at]], *base = path_name(path);
	char there[PATH_MAX + NAME_MAX + 2];
	snprintf(there, sizeof there, "%s/%s", ask.dir, base);
	if (lstat(there, &ask_old) != 0 || lstat(path, &ask_new) != 0) {   /* (gone meanwhile: no question) */
		ask.at++;
		ask_next();
		return;
	}
	int folder = S_ISDIR(ask_old.st_mode) && S_ISDIR(ask_new.st_mode), rest = ask.nconf - ask.at - 1;
	char t[NAME_MAX + 512], o[160], w[160], *more = NULL;
	if (folder) {
		snprintf(t, sizeof t, _("This folder already contains a folder named '%s'.\n\nIf the files in the existing folder "
		                        "have the same names as files in the folder you are moving or copying, they will be "
		                        "replaced. Do you still want to move or copy the folder?"), base);
		if ((more = strstr(t, "\n\n")))   /* (in two: a label holds only so much) */
			*more = 0, more += 2;
	} else
		snprintf(t, sizeof t, S_ISDIR(ask_old.st_mode) ? _("This folder already contains a folder named '%s'.")
		                                               : _("This folder already contains a file named '%s'."), base);
	int tw = folder ? 366 : 412, lh = font_height(ui_font(0)) + 1;
	int th = ui_text_lines(t, tw, 0) * lh, mh = more ? ui_text_lines(more, tw, 0) * lh : 0;
	int top = folder ? th + lh + mh : th;   /* (the height of the words: a long name takes more lines) */
	top = top < (folder ? 80 : 32) ? folder ? 80 : 32 : top;
	int bottom = top + (folder ? 22 : 152) + (rest > 0 ? 28 : 4);   /* (where the buttons go) */
	ask_win = ui_window(folder ? _("Confirm Folder Replace") : _("Confirm File Replace"), 440, bottom + 23 + 12, 1);
	if (!ask_win) {
		ask_cancel(NULL);
		return;
	}
	ask_win->on_close = ask_closed;
	int y = 14;
	if (folder) {
		Widget *pic = ui_add(ask_win, UI_CUSTOM, 14, y, 32, 32, "");
		pic->draw = draw_old;
		ui_add(ask_win, UI_LABEL, 60, y, tw, th, t);
		if (more)
			ui_add(ask_win, UI_LABEL, 60, y + th + lh, tw, mh, more);
		y += top + 8;
	} else {
		ui_add(ask_win, UI_LABEL, 14, y, tw, top, t);
		y += top + 8;
		ui_add(ask_win, UI_LABEL, 14, y, 412, 16, _("Would you like to replace the existing one"));
		y += 22;
		Widget *pic = ui_add(ask_win, UI_CUSTOM, 40, y, 32, 32, "");
		pic->draw = draw_old;
		about(&ask_old, o, sizeof o);
		ui_add(ask_win, UI_LABEL, 82, y + 8, 344, 16, o);
		y += 42;
		ui_add(ask_win, UI_LABEL, 14, y, 412, 16, _("with this one?"));
		y += 22;
		pic = ui_add(ask_win, UI_CUSTOM, 40, y, 32, 32, "");
		pic->draw = draw_new;
		about(&ask_new, w, sizeof w);
		ui_add(ask_win, UI_LABEL, 82, y + 8, 344, 16, w);
		y += 44;
	}
	ask_all = NULL;
	if (rest > 0) {
		char all[160];
		snprintf(all, sizeof all, P_("Do this for the next conflict", "Do this for the next %d conflicts", rest), rest);
		ask_all = ui_add(ask_win, UI_CHECK, 14, y, 412, 18, all);
	}
	y = bottom;
	static const char *const labels[4] = {N_("Replace"), N_("Rename"), N_("Skip"), N_("Cancel")};
	void (*const fns[4])(Widget *) = {ask_replace, ask_rename, ask_skip, ask_cancel};
	Widget *b[4];
	int bw = 75;   /* (all as wide as the longest caption needs, while there's room) */
	for (int i = 0; i < 4; i++)
		bw = ui_text_w(_(labels[i]), 0) + 18 > bw ? ui_text_w(_(labels[i]), 0) + 18 : bw;
	bw = bw > 98 ? 98 : bw;
	for (int i = 0; i < 4; i++) {
		b[i] = ui_add(ask_win, UI_BUTTON, 440 - 14 - (4 - i) * (bw + 6) + 6, y, bw, 23, _(labels[i]));
		b[i]->on_change = fns[i];
	}
	b[0]->is_default = 1;
	b[3]->is_cancel = 1;
	ask_win->focus = b[0];
	ui_show(ask_win);
}

int xfer_busy(void) { return fs_busy() || ask.paths; }

int xfer_start(char **paths, int n, const char *dir, int move, int was_cut, void (*after)(int ok))
{
	if (!n || xfer_busy())
		return -1;
	/* the ones with a namesake there (a copy into its own folder is "Copy of x", a move there nothing: not those) */
	int *conf = calloc((size_t)n, sizeof *conf), nconf = 0;
	if (!conf)
		return -1;
	for (int i = 0; i < n; i++) {
		const char *base = path_name(paths[i]);
		char there[PATH_MAX + NAME_MAX + 2];
		struct stat st;
		snprintf(there, sizeof there, "%s/%s", dir, base);
		if ((int)strlen(dir) == (int)(base - paths[i] - 1) && !strncmp(dir, paths[i], strlen(dir)))
			continue;
		if (lstat(there, &st) == 0)
			conf[nconf++] = i;
	}
	if (!nconf) {
		free(conf);
		return xfer_go(paths, n, dir, move, was_cut, NULL, after);
	}
	ask.paths = calloc((size_t)n, sizeof *ask.paths);   /* (the caller's go when it returns: ours, kept) */
	ask.acts = calloc((size_t)n, 1);
	if (!ask.paths || !ask.acts) {
		free(conf);
		ask_free();
		return -1;
	}
	for (int i = 0; i < n; i++)
		if (!(ask.paths[ask.n++] = strdup(paths[i]))) {
			free(conf);
			ask_free();
			return -1;
		}
	snprintf(ask.dir, sizeof ask.dir, "%s", dir);
	ask.move = move, ask.was_cut = was_cut, ask.after = after;
	ask.conf = conf, ask.nconf = nconf, ask.at = 0;
	ask_next();
	return 0;
}
