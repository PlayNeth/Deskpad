/* The Explorer window's Properties box, and the sizes of folders counted for it and for the status bar. */
#define _GNU_SOURCE         /* (nftw, pipe2) */
#include "window.h"
#include "exif.h"
#include "i18n.h"

#include <errno.h>
#include <ftw.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <unistd.h>

/* sizes of folders, counted in a child process (a big tree mustn't hold the window up): it writes
 * "bytes files folders" lines as it goes, and "... done" at the end. Two at once: Properties' (the sheet shows
 * the count rising) and the selection's (the status bar and the pane, for folders selected). */
typedef struct Du {
	int fd;
	pid_t pid;
	char line[128];
	size_t len;
	long long bytes;
	long files, dirs;
	int done;
	void (*show)(struct Du *d);
} Du;

static off_t du_total;   /* (the child's counts) */
static long du_files, du_dirs, du_seen;

static void du_report(int done)
{
	char t[96];
	int l = snprintf(t, sizeof t, "%lld %ld %ld%s\n", (long long)du_total, du_files, du_dirs, done ? " done" : "");
	if (write(1, t, (size_t)l) < 0)
		_exit(1);
}

static int du_one(const char *p, const struct stat *st, int flag, struct FTW *f)
{
	(void)p;
	if (flag == FTW_F || flag == FTW_SL)
		du_total += st->st_size, du_files++;
	else if (flag == FTW_D && f->level > 0)
		du_dirs++;
	if (++du_seen % 4096 == 0)
		du_report(0);
	return 0;
}

void piped_stop(int *fd, pid_t *pid)
{
	if (*fd >= 0) {
		ui_unwatch(*fd);
		close(*fd);
		*fd = -1;
	}
	if (*pid > 0) {
		kill(*pid, SIGKILL);
		while (waitpid(*pid, NULL, 0) < 0 && errno == EINTR)
			;
		*pid = -1;
	}
}

int piped_start(int *fd, pid_t *pid)
{
	int fds[2];
	pid_t p = -1;
	*fd = -1, *pid = -1;
	if (pipe2(fds, O_CLOEXEC) == 0 && (p = fork()) < 0)
		close(fds[0]), close(fds[1]);
	if (p < 0)
		return 0;
	if (p == 0) {
		close(fds[0]);
		dup2(fds[1], 1);
		if (fds[1] > 2)
			close(fds[1]);
		return 1;
	}
	close(fds[1]);
	*pid = p, *fd = fds[0];
	return 0;
}

static void du_stop(Du *d) { piped_stop(&d->fd, &d->pid); }

static void du_readable(void *arg)
{
	Du *d = arg;
	char buf[512];
	ssize_t r = read(d->fd, buf, sizeof buf);
	if (r < 0 && (errno == EINTR || errno == EAGAIN))
		return;
	if (r <= 0) {   /* (the end, or it failed: what we have stands) */
		du_stop(d);
		if (!d->done) {
			d->done = 1;
			d->show(d);
		}
		return;
	}
	for (ssize_t i = 0; i < r; i++) {
		if (buf[i] != '\n') {
			if (d->len < sizeof d->line - 1)
				d->line[d->len++] = buf[i];
			continue;
		}
		d->line[d->len] = 0;
		d->len = 0;
		char tail[8] = "";
		if (sscanf(d->line, "%lld %ld %ld %7s", &d->bytes, &d->files, &d->dirs, tail) >= 3) {
			d->done = !strcmp(tail, "done");
			d->show(d);
		}
	}
}

static void du_start(Du *d, char **paths, int n)
{
	du_stop(d);
	d->bytes = 0, d->files = d->dirs = 0, d->done = 0, d->len = 0;
	if (piped_start(&d->fd, &d->pid)) {
		du_total = 0, du_files = du_dirs = du_seen = 0;
		for (int i = 0; i < n; i++)
			nftw(paths[i], du_one, 32, FTW_PHYS);
		du_report(1);
		_exit(0);
	}
	if (d->fd < 0) {
		d->done = 1;   /* (it can't be counted: said to be nothing, not "Calculating..." for good) */
		d->show(d);
		return;
	}
	ui_watch(d->fd, du_readable, d);
}

/* Properties' count: its Size and Contains lines */
static Widget *size_label, *contains_label;

/* "3 Files, 1 Folder" */
static void facts_counts(char *out, size_t n, long files, long dirs, const char *more)
{
	char fl[48], dl[48];
	snprintf(fl, sizeof fl, P_("%ld File", "%ld Files", files), files);
	snprintf(dl, sizeof dl, P_("%ld Folder", "%ld Folders", dirs), dirs);
	snprintf(out, n, _("%s, %s%s"), fl, dl, more);
}

static void props_du_show(Du *d)
{
	char sz[64], t[160];
	fs_size_text((off_t)d->bytes, sz, sizeof sz);
	if (size_label) {
		snprintf(t, sizeof t, _("%s (%lld bytes)%s"), sz, d->bytes, d->done ? "" : "...");
		ui_set_text(size_label, t);
		ui_damage(size_label);
	}
	if (contains_label) {
		facts_counts(t, sizeof t, d->files, d->dirs, d->done ? "" : "...");
		ui_set_text(contains_label, t);
		ui_damage(contains_label);
	}
}

static Du props_du = {.fd = -1, .pid = -1, .show = props_du_show};

/* the selection's count: the folders selected, added up for the status bar and the pane */
static void sel_du_show(Du *d)
{
	(void)d;
	update_status();
}

static Du sel_du = {.fd = -1, .pid = -1, .show = sel_du_show};
static uint64_t sel_key;   /* (which folders it's counting: started again only when they change) */

off_t selection_size(const int *sel, int n, int *counting)
{
	off_t files = 0;
	uint64_t key = 1469598103934665603ull;
	int dirs = 0;
	for (int i = 0; i < n; i++) {
		if (!ents[sel[i]].dir) {
			files += ents[sel[i]].size;
			continue;
		}
		dirs++;
		for (const char *c = ents[sel[i]].name; *c; c++)
			key = (key ^ (unsigned char)*c) * 1099511628211ull;
		key = (key ^ '/') * 1099511628211ull;
	}
	*counting = 0;
	if (!dirs || in_computer) {
		du_stop(&sel_du);
		sel_key = 0;
		return files;
	}
	for (const char *c = cwd; *c; c++)
		key = (key ^ (unsigned char)*c) * 1099511628211ull;
	if (key != sel_key) {
		sel_key = key;
		char **paths = calloc((size_t)dirs, sizeof *paths);
		int np = 0;
		for (int i = 0; paths && i < n; i++) {
			char p[PATH_MAX];
			if (ents[sel[i]].dir && (path_of(sel[i], p, sizeof p), *p) && (paths[np] = strdup(p)))
				np++;
		}
		if (np)
			du_start(&sel_du, paths, np);
		else
			du_stop(&sel_du), sel_du.bytes = 0, sel_du.done = 1;
		for (int i = 0; i < np; i++)
			free(paths[i]);
		free(paths);
	}
	*counting = !sel_du.done;
	return files + (off_t)sel_du.bytes;
}

UiSheet *props;
static Widget *ro_check, *exec_check, *name_edit;
static int ro_was, exec_was;
static char props_path[PATH_MAX];
/* the Audio page: a music file's tags, each in a box of its own (as they were when it opened, to tell a change) */
enum { TG_TITLE, TG_ARTIST, TG_ALBUM, TG_YEAR, TG_TRACK, TG_GENRE, TG_COMMENT, NTG };
static Widget *tag_edit[NTG];
static Tags tags_were;
/* (several music files at once: theirs, and in tags_were what they all agree on; a box that isn't touched
 * leaves each file's own) */
static char **tag_paths;
static int ntag_paths;

static void tag_paths_free(void)
{
	for (int i = 0; i < ntag_paths; i++)
		free(tag_paths[i]);
	free(tag_paths);
	tag_paths = NULL;
	ntag_paths = 0;
}

/* the boxes that were changed, written into the file (into each of the files) */
static void tags_apply(void)
{
	if (!tag_edit[TG_TITLE])
		return;
	Tags now = tags_were;
	snprintf(now.title, sizeof now.title, "%.255s", tag_edit[TG_TITLE]->text);
	snprintf(now.artist, sizeof now.artist, "%.255s", tag_edit[TG_ARTIST]->text);
	snprintf(now.album, sizeof now.album, "%.255s", tag_edit[TG_ALBUM]->text);
	snprintf(now.genre, sizeof now.genre, "%.127s", tag_edit[TG_GENRE]->text);
	snprintf(now.comment, sizeof now.comment, "%s", tag_edit[TG_COMMENT]->text);
	now.year = (unsigned)strtoul(tag_edit[TG_YEAR]->text, NULL, 10);
	now.track = (unsigned)strtoul(tag_edit[TG_TRACK]->text, NULL, 10);
	int title = strcmp(now.title, tags_were.title) != 0, artist = strcmp(now.artist, tags_were.artist) != 0,
	    album = strcmp(now.album, tags_were.album) != 0, genre = strcmp(now.genre, tags_were.genre) != 0,
	    comment = strcmp(now.comment, tags_were.comment) != 0, year = now.year != tags_were.year,
	    track = now.track != tags_were.track, failed = 0;
	if (!(title || artist || album || genre || comment || year || track))
		return;
	for (int i = 0; i < (ntag_paths ? ntag_paths : 1); i++) {
		const char *path = ntag_paths ? tag_paths[i] : props_path;
		Tags t;
		if (!tags_read(path, &t)) {
			failed++;
			continue;
		}
		if (title)
			memcpy(t.title, now.title, sizeof t.title);
		if (artist)
			memcpy(t.artist, now.artist, sizeof t.artist);
		if (album)
			memcpy(t.album, now.album, sizeof t.album);
		if (genre)
			memcpy(t.genre, now.genre, sizeof t.genre);
		if (comment)
			memcpy(t.comment, now.comment, sizeof t.comment);
		if (year)
			t.year = now.year;
		if (track)
			t.track = now.track;
		failed += tags_write(path, &t) != 0;
	}
	if (failed)
		ui_message(_("Properties"), ntag_paths ? _("The tags couldn't be saved to some of the files.")
		                                       : _("The tags couldn't be saved to the file."));
	if (failed < (ntag_paths ? ntag_paths : 1))
		tags_were = now;
}

/* OK / Apply: the new name, the read-only box (each only if it changed) */
static void props_apply(UiWindow *uw)
{
	(void)uw;
	const char *base = strrchr(props_path, '/');
	base = base ? base + 1 : props_path;
	if (name_edit && !name_edit->disabled && *name_edit->text && strcmp(name_edit->text, base)) {
		const char *want = name_edit->text;
		char to[PATH_MAX];
		int dl = (int)(base - props_path);
		if (strlen(want) > NAME_MAX || strchr(want, '/') || !strcmp(want, ".") || !strcmp(want, ".."))
			ui_message(_("Properties"), _("A file name can't be '.' or '..', or contain a '/'."));
		else if (snprintf(to, sizeof to, "%.*s%s", dl, props_path, want) >= (int)sizeof to)
			ui_message(_("Properties"), _("That name is too long."));
		else if (access(to, F_OK) == 0)
			ui_message(_("Properties"), _("There is already a file by that name."));
		else if (rename(props_path, to) != 0)
			ui_message(_("Properties"), _("The file couldn't be renamed."));
		else
			snprintf(props_path, sizeof props_path, "%s", to);
	}
	tags_apply();   /* (before the read-only box: ticked now, the file can still be written this once) */
	struct stat st;
	if (ro_check && ro_check->value != ro_was && stat(props_path, &st) == 0) {
		mode_t m = ro_check->value ? st.st_mode & ~(mode_t)(S_IWUSR | S_IWGRP | S_IWOTH) : st.st_mode | S_IWUSR;
		if (chmod(props_path, m & 07777) != 0)
			ui_message(_("Properties"), _("The attributes couldn't be changed."));
		else
			ro_was = ro_check->value;
	}
	if (exec_check && exec_check->value != exec_was && stat(props_path, &st) == 0) {
		/* (on: run by whoever may read it, as chmod +x; off: by nobody) */
		mode_t x = S_IXUSR | (st.st_mode & S_IRGRP ? S_IXGRP : 0) | (st.st_mode & S_IROTH ? S_IXOTH : 0);
		mode_t m = exec_check->value ? st.st_mode | x : st.st_mode & ~(mode_t)(S_IXUSR | S_IXGRP | S_IXOTH);
		if (chmod(props_path, m & 07777) != 0)
			ui_message(_("Properties"), _("The attributes couldn't be changed."));
		else
			exec_was = exec_check->value;
	}
	checksums_again();
	load(1);
}

static void props_changed(Widget *wd)
{
	(void)wd;
	if (props)
		ui_sheet_changed(props);
}

int props_only;   /* (deskpad-explorer --properties: that window alone, and done when it closes) */

static void props_gone(UiWindow *uw)
{
	(void)uw;
	if (props_only)
		ui_quit();
	du_stop(&props_du);
	checksums_gone();
	size_label = contains_label = NULL;
	props = NULL;
	ro_check = exec_check = name_edit = NULL;
	memset(tag_edit, 0, sizeof tag_edit);
	tag_paths_free();
}

/* a number's box: digits only (what else is typed goes) */
static void digits_only(Widget *wd)
{
	char *o = wd->text;
	for (const char *p = wd->text; *p; p++)
		if (*p >= '0' && *p <= '9')
			*o++ = *p;
	if (*o) {
		*o = 0;
		ui_edit_select(wd, (int)strlen(wd->text), (int)strlen(wd->text));
	}
	if (props)
		ui_sheet_changed(props);
}

/* an etched line across a page (Windows' separators in property sheets) */
static char props_icon[128];

static void draw_props_icon(Widget *wd, Surface *s)
{
	if (!icons_show(s, props_icon, wd->x, wd->y, 32))
		icons_show(s, "application-octet-stream", wd->x, wd->y, 32);
}

/* what the window is about (several things: nothing's filled in), and its path into props_path */
static void props_target(const int *sel, int n, Entry *e)
{
	if (n == 1) {
		path_of(sel[0], props_path, sizeof props_path);
		*e = ents[sel[0]];
	} else if (n == 0) {   /* nothing selected: the folder itself */
		snprintf(props_path, sizeof props_path, "%s", cwd);
		fs_describe(cwd, 1, e);
		const char *b = strrchr(cwd, '/');
		e->name = (char *)(b && b[1] ? b + 1 : cwd);
		e->dir = 1;
	}
}

/* another file's tags, beside those of the ones before it */
static void tags_agree(const Tags *t)
{
	if (strcmp(t->title, tags_were.title))   /* (what they don't agree on: blank) */
		*tags_were.title = 0;
	if (strcmp(t->artist, tags_were.artist))
		*tags_were.artist = 0;
	if (strcmp(t->album, tags_were.album))
		*tags_were.album = 0;
	if (strcmp(t->genre, tags_were.genre))
		*tags_were.genre = 0;
	if (strcmp(t->comment, tags_were.comment))
		*tags_were.comment = 0;
	if (t->year != tags_were.year)
		tags_were.year = 0;
	if (t->track != tags_were.track)
		tags_were.track = 0;
}

/* several, all of them music: their tags changed together (1: they are, and tags_were is what they agree on) */
static int tags_of_all(const int *sel, int n)
{
	tag_paths = calloc((size_t)n, sizeof *tag_paths);
	int all = tag_paths != NULL, seconds = 0;
	for (int i = 0; all && i < n; i++) {
		const Entry *s = &ents[sel[i]];
		char p[PATH_MAX];
		Tags t;
		path_of(sel[i], p, sizeof p);
		all = !s->dir && s->type && (!strncmp(s->type, "audio/", 6) || !strcmp(s->type, "application/ogg")) && *p &&
		      tags_read(p, &t) && (tag_paths[ntag_paths] = strdup(p));
		if (!all)
			break;
		seconds += t.seconds;
		if (!ntag_paths++) {
			tags_were = t;
			continue;
		}
		tags_agree(&t);
	}
	if (all) {
		tags_were.seconds = seconds;
		tags_were.kbps = tags_were.hz = tags_were.channels = 0;
	} else
		tag_paths_free();
	return all;
}

/* the General page's lines: "Type:", "Location:"... */
typedef struct {
	const char *labels[8];
	char values[8][PATH_MAX + 64];
	int n, size_row, contains_row, count;   /* count: sizes to add up in the background */
} Facts;

static void facts_of_many(Facts *r, const int *sel, int n)
{
	int files = 0, dirs = 0;
	for (int i = 0; i < n; i++) {
		files += !ents[sel[i]].dir;
		dirs += ents[sel[i]].dir;
	}
	r->labels[r->n] = _("Type:"), r->n++;
	facts_counts(r->values[0], sizeof r->values[0], files, dirs, "");
	r->labels[r->n] = _("Location:"), snprintf(r->values[r->n++], sizeof r->values[0], "%s", cwd);
	r->size_row = r->n;
	r->labels[r->n] = _("Size:"), snprintf(r->values[r->n++], sizeof r->values[0], "%s", _("Calculating..."));
	r->contains_row = r->n;
	r->labels[r->n] = _("Contains:"), snprintf(r->values[r->n++], sizeof r->values[0], "%s", _("Calculating..."));
	r->count = 1;
}

static void facts_of_one(Facts *r, const Entry *e, const struct stat *st)
{
	char sz[64];
	r->labels[r->n] = _("Type:"), snprintf(r->values[r->n++], sizeof r->values[0], "%s", e->desc);
	char loc[PATH_MAX];
	snprintf(loc, sizeof loc, "%s", props_path);
	char *slash = strrchr(loc, '/');
	if (slash)
		*(slash == loc ? slash + 1 : slash) = 0;
	r->labels[r->n] = _("Location:"), snprintf(r->values[r->n++], sizeof r->values[0], "%s", loc);
	r->size_row = r->n;
	if (S_ISDIR(st->st_mode)) {   /* a folder: what's in it, added up (in the background) */
		r->labels[r->n] = _("Size:"), snprintf(r->values[r->n++], sizeof r->values[0], "%s", _("Calculating..."));
		r->contains_row = r->n;
		r->labels[r->n] = _("Contains:"), snprintf(r->values[r->n++], sizeof r->values[0], "%s", _("Calculating..."));
		r->count = 1;
	} else {
		fs_size_text(st->st_size, sz, sizeof sz);
		r->labels[r->n] = _("Size:"), snprintf(r->values[r->n++], sizeof r->values[0], _("%s (%lld bytes)%s"), sz,
		                                        (long long)st->st_size, "");
	}
	i18n_when(st->st_mtime, sz, sizeof sz);
	r->labels[r->n] = _("Modified:"), snprintf(r->values[r->n++], sizeof r->values[0], "%s", sz);
	i18n_when(st->st_atime, sz, sizeof sz);
	r->labels[r->n] = _("Accessed:"), snprintf(r->values[r->n++], sizeof r->values[0], "%s", sz);
}

/* (the y below them) */
static int facts_show(UiWindow *uw, int px, int y, int pw, const Facts *r)
{
	int lh = font_height(ui_font(0)) + 1;
	for (int i = 0; i < r->n; i++) {   /* (a long location wraps: up to three lines, the rest cut with "...") */
		int lines = ui_text_lines(r->values[i], pw - 70, 0);
		lines = lines < 1 ? 1 : lines > 3 ? 3 : lines;
		ui_add(uw, UI_LABEL, px, y, 66, 16, r->labels[i]);
		Widget *v = ui_add(uw, UI_LABEL, px + 70, y, pw - 70, lines > 1 ? lines * lh : 16, r->values[i]);
		v->clip = 1;
		if (i == r->size_row)
			size_label = v;
		else if (i == r->contains_row)
			contains_label = v;
		y += lines > 1 ? lines * lh + 4 : 20;
	}
	return y;
}

/* what's in the folder (or in all that's selected), added up in the background */
static void props_count(const int *sel, int n)
{
	char **paths = calloc((size_t)(n > 1 ? n : 1), sizeof *paths);
	int np = 0;
	for (int i = 0; paths && i < (n > 1 ? n : 1); i++) {
		char p[PATH_MAX];
		if (n > 1)
			path_of(sel[i], p, sizeof p);
		else
			snprintf(p, sizeof p, "%s", props_path);
		if (*p && (paths[np] = strdup(p)))
			np++;
	}
	if (np)
		du_start(&props_du, paths, np);
	for (int i = 0; i < np; i++)
		free(paths[i]);
	free(paths);
}

static void attributes_show(UiWindow *uw, int px, int y, int pw, const Entry *e, const struct stat *st)
{
	ui_add(uw, UI_CUSTOM, px, y + 2, pw, 2, "")->draw = ui_draw_etched;
	y += 14;
	ui_add(uw, UI_LABEL, px, y + 2, 66, 16, _("Attributes:"));
	ro_check = ui_add(uw, UI_CHECK, px + 70, y, 100, 18, _("Read-only"));
	ro_check->value = ro_was = access(props_path, W_OK) != 0;
	ro_check->on_change = props_changed;
	Widget *hid = ui_add(uw, UI_CHECK, px + 180, y, 80, 18, _("Hidden"));
	hid->value = e->hidden;
	hid->disabled = 1;   /* (on Linux, hidden is a name starting with '.': rename it to change) */
	if (S_ISREG(st->st_mode)) {   /* (a script, an AppImage, a program: allowed to run, or not) */
		exec_check = ui_add(uw, UI_CHECK, px + 70, y + 22, pw - 70, 18, _("Allow running as a program"));
		exec_check->value = exec_was = (st->st_mode & S_IXUSR) != 0;
		exec_check->disabled = st->st_uid != geteuid();   /* (only its owner can change it) */
		exec_check->on_change = props_changed;
	}
}

static void add_general_page(UiWindow *uw, int px, int py, int pw, const int *sel, int n, const Entry *e)
{
	char t[PATH_MAX + 64];
	Widget *ic = ui_add(uw, UI_CUSTOM, px, py, 32, 32, "");
	ic->draw = draw_props_icon;
	snprintf(props_icon, sizeof props_icon, "%s", n > 1 ? "" : (e->icon ? e->icon : ""));
	if (n > 1)
		snprintf(t, sizeof t, P_("%d item", "%d items", n), n);
	else
		snprintf(t, sizeof t, "%s", e->name ? e->name : "");
	name_edit = ui_add(uw, UI_EDIT, px + 70, py + 6, pw - 70, 21, t);
	name_edit->disabled = n != 1;   /* (several, or the folder we're in: not renamed from here) */
	name_edit->on_change = props_changed;
	int y = py + 46;
	struct stat st;
	int have = n <= 1 && stat(props_path, &st) == 0;
	Facts r;
	r.n = r.count = 0;
	r.size_row = r.contains_row = -1;
	if (n > 1)
		facts_of_many(&r, sel, n);
	else if (have)
		facts_of_one(&r, e, &st);
	ui_add(uw, UI_CUSTOM, px, y - 6, pw, 2, "")->draw = ui_draw_etched;
	y += 6;
	y = facts_show(uw, px, y, pw, &r);
	if (r.count)
		props_count(sel, n);
	if (have)
		attributes_show(uw, px, y, pw, e, &st);
}

/* what a picture's camera wrote in it */
static void add_image_page(UiWindow *uw, int px, int py, int pw, int page, const ExifRow *exif, int nexif)
{
	char t[PATH_MAX + 64];
	int y = py + 4, lh = font_height(ui_font(0)) + 1;
	for (int i = 0; i < nexif; i++) {
		int lines = ui_text_lines(exif[i].value, pw - 150, 0);
		lines = lines < 1 ? 1 : lines > 3 ? 3 : lines;
		snprintf(t, sizeof t, _("%s:"), exif[i].label);
		ui_on_page(ui_add(uw, UI_LABEL, px, y, 146, 16, t), props->tabs, page);
		Widget *v = ui_add(uw, UI_LABEL, px + 150, y, pw - 150, lines > 1 ? lines * lh : 16, exif[i].value);
		v->clip = 1;
		ui_on_page(v, props->tabs, page);
		y += lines > 1 ? lines * lh + 2 : 17;
	}
}

/* a music file's length and how it was recorded: not for changing */
static void audio_facts(UiWindow *uw, int px, int y, int pw, int page)
{
	const Tags *g = &tags_were;
	char v[4][64] = {"", "", "", ""};
	const char *const names[4] = {_("Length:"), _("Bit rate:"), _("Sample rate:"), _("Channels:")};
	if (g->seconds >= 3600)
		snprintf(v[0], sizeof v[0], "%d:%02d:%02d", g->seconds / 3600, g->seconds / 60 % 60, g->seconds % 60);
	else if (g->seconds > 0)
		snprintf(v[0], sizeof v[0], "%d:%02d", g->seconds / 60, g->seconds % 60);
	if (g->kbps > 0)
		snprintf(v[1], sizeof v[1], _("%d kbps"), g->kbps);
	if (g->hz > 0)
		snprintf(v[2], sizeof v[2], _("%d Hz"), g->hz);
	if (g->channels > 0)
		snprintf(v[3], sizeof v[3], "%s", g->channels == 1 ? _("Mono") : g->channels == 2 ? _("Stereo") : "");
	if (g->channels > 2)
		snprintf(v[3], sizeof v[3], "%d", g->channels);
	for (int i = 0; i < 4; i++) {
		if (!*v[i])
			continue;
		ui_on_page(ui_add(uw, UI_LABEL, px, y, 126, 16, names[i]), props->tabs, page);
		ui_on_page(ui_add(uw, UI_LABEL, px + 130, y, pw - 130, 16, v[i]), props->tabs, page);
		y += 18;
	}
}

static void page_shown(Widget *tabs)
{
	(void)tabs;
	checksums_shown();
}

static void add_audio_page(UiWindow *uw, int px, int py, int pw, int page)
{
	const Tags *g = &tags_were;
	const struct { const char *label, *text; int w; } f[NTG] = {
		[TG_TITLE] = {_("Title:"), g->title, 0},     [TG_ARTIST] = {_("Artist:"), g->artist, 0},
		[TG_ALBUM] = {_("Album:"), g->album, 0},     [TG_YEAR] = {_("Year:"), NULL, 60},
		[TG_TRACK] = {_("Track:"), NULL, 60},        [TG_GENRE] = {_("Genre:"), g->genre, 0},
		[TG_COMMENT] = {_("Comment:"), g->comment, 0},
	};
	char num[16];
	int writable = ntag_paths || access(props_path, W_OK) == 0;
	int y = py + 6;
	for (int i = 0; i < NTG; i++) {
		const char *text = f[i].text;
		if (!text) {
			unsigned v = i == TG_YEAR ? g->year : g->track;
			snprintf(num, sizeof num, "%u", v);
			text = v ? num : "";
		}
		ui_on_page(ui_add(uw, UI_LABEL, px, y + 3, 76, 16, f[i].label), props->tabs, page);
		tag_edit[i] = ui_add(uw, UI_EDIT, px + 80, y, f[i].w ? f[i].w : pw - 80, 21, text);
		tag_edit[i]->on_change = f[i].text ? props_changed : digits_only;
		/* (several files: not one title and one track number for them all) */
		tag_edit[i]->disabled = !writable || (ntag_paths && (i == TG_TITLE || i == TG_TRACK));
		ui_on_page(tag_edit[i], props->tabs, page);
		y += 27;
	}
	Widget *sep = ui_add(uw, UI_CUSTOM, px, y + 4, pw, 2, "");
	sep->draw = ui_draw_etched;
	ui_on_page(sep, props->tabs, page);
	y += 16;
	if (ntag_paths) {
		Widget *hint = ui_add(uw, UI_LABEL, px, y, pw, 30,
		                      _("A box left as it is keeps what each file has. What's typed in one goes to all of them."));
		ui_on_page(hint, props->tabs, page);
		y += 36;
	}
	audio_facts(uw, px, y, pw, page);
}

void show_properties(void)
{
	int sel[MAX_SEL], n = selected(sel, MAX_SEL);
	if (in_computer) {   /* (a disk's own) */
		const Volume *v = n == 1 ? volume_of(sel[0]) : NULL;
		char key[300];
		if (v) {
			snprintf(key, sizeof key, "disk:%s", v->obj);
			drive_properties(key);
		}
		return;
	}
	if (props)
		ui_close(props->win);   /* (its on_destroy forgets the widgets) */
	du_stop(&props_du);
	ro_check = exec_check = name_edit = NULL;
	memset(tag_edit, 0, sizeof tag_edit);
	tag_paths_free();
	Entry e = {0};
	props_target(sel, n, &e);
	/* a picture with something from its camera in it has an Image page, a music file an Audio page */
	const char *tabs[4] = {_("General")};
	static ExifRow exif[20];
	int ntabs = 1, nexif = 0, image_page = -1, audio_page = -1, sums_page = -1;
	if (n == 1 && !e.dir && e.type && !strncmp(e.type, "image/", 6) && (nexif = exif_read(props_path, exif, 20)) > 0)
		tabs[image_page = ntabs++] = _("Image");
	if (n == 1 && !e.dir && e.type && (!strncmp(e.type, "audio/", 6) || !strcmp(e.type, "application/ogg")) &&
	    tags_read(props_path, &tags_were))
		tabs[audio_page = ntabs++] = _("Audio");
	if (n > 1 && n <= 500 && tags_available() && tags_of_all(sel, n))
		tabs[audio_page = ntabs++] = _("Audio");
	struct stat st;
	if (n == 1 && stat(props_path, &st) == 0 && S_ISREG(st.st_mode))
		tabs[sums_page = ntabs++] = _("Checksums");
	char title[NAME_MAX + 64];
	const char *tnm = n > 1 ? _("Multiple Items") : (e.name ? e.name : "");
	snprintf(title, sizeof title, _("%s Properties"), tnm);
	/* (a photo with everything in it has more rows than the page is tall) */
	props = ui_sheet(title, tabs, ntabs, 360, nexif > 15 ? 400 + (nexif - 15) * 18 : 400,
	                 n > 1 && !ntag_paths ? NULL : props_apply);
	if (!props)
		return;
	UiWindow *uw = props->win;
	uw->on_destroy = props_gone;
	int px, py, pw, ph;
	ui_sheet_page_rect(props, &px, &py, &pw, &ph);
	add_general_page(uw, px, py, pw, sel, n, &e);
	if (ntabs > 1)   /* (all of that is the General page's) */
		for (Widget *w = uw->first; w; w = w->next)
			if (w != props->tabs && w != props->ok && w != props->cancel && w != props->apply)
				ui_on_page(w, props->tabs, 0);
	if (image_page >= 0)
		add_image_page(uw, px, py, pw, image_page, exif, nexif);
	if (audio_page >= 0)
		add_audio_page(uw, px, py, pw, audio_page);
	if (sums_page >= 0) {
		checksums_page(props, sums_page, props_path);
		props->tabs->on_change = page_shown;
	}
	uw->focus = props->ok;
	ui_show(uw);
}
