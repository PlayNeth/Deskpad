/* deskpad-archive: testing an archive, deleting from it and adding to it, and drag and drop both ways. */
#define _GNU_SOURCE
#include "window.h"
#include "../explorer/explorer.h"
#include "browse.h"
#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---------- test, delete, add ---------- */

static long long file_bytes(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 ? (long long)st.st_size : 0;
}

void simple_cancel(void)
{
	job_cancel(job);
}

static void test_done(int ok, const char *out, void *arg)
{
	(void)arg;
	int cancelled = job_cancelled(job);
	job = NULL;
	progress_close();
	update_ui();
	if (cancelled)
		return;
	char t[PATH_MAX + 100];
	if (ok) {
		snprintf(t, sizeof t, _("No errors were found in %s."), path_name(arc.file));
		ui_message(_("Test"), t);
	} else if (arc_wants_password(out)) {
		arc.password[0] = 0;
		ui_message(_("Test"), _("The password isn't right, or the archive needs one."));
	} else {
		snprintf(t, sizeof t, _("Errors were found in %s."), path_name(arc.file));
		tool_error(_("Test"), t, out);
	}
}

static void test_run(void)
{
	char text[PATH_MAX + 100];
	snprintf(text, sizeof text, _("Testing %s..."), path_name(arc.file));
	job = job_run(arc_test_cmd(&arc), NULL, arc.backend == B_BSDTAR ? "/dev/null" : NULL, 0, ex_line, test_done, NULL);
	if (!job) {
		ui_message(_("Test"), _("The program that tests this kind of archive couldn't be started."));
		return;
	}
	progress_open(win, _("Test"), text, WAY_NONE, arc.backend == B_7Z || arc.backend == B_UNRAR || arc.backend == B_TAR ? arc.n : 0,
	              simple_cancel);
	/* (tar reads what the compressor gives it, bsdtar writes it all out; the others read the archive) */
	long long bytes = 0;
	for (int i = 0; i < arc.n; i++)
		bytes += arc.e[i].size > 0 ? arc.e[i].size : 0;
	int unpacked = arc.backend == B_BSDTAR || (arc.backend == B_TAR && arc.comp);
	progress_measure(job, arc.backend == B_BSDTAR ? BY_WRITTEN : BY_READ, unpacked ? bytes : file_bytes(arc.file), NULL, arc.file);
	update_ui();
}

void cmd_test(void)
{
	if (!loaded || job)
		return;
	if (arc.has_enc && !*arc.password)
		ask_password(0, test_run, NULL);
	else
		test_run();
}

static char change_list[PATH_MAX], stage[PATH_MAX];

static void change_done(int ok, const char *out, void *arg)
{
	const char *title = arg;
	int cancelled = job_cancelled(job);
	job = NULL;
	progress_close();
	if (*change_list)
		unlink(change_list);
	change_list[0] = 0;
	if (*stage)
		rm_rf(stage);
	stage[0] = 0;
	if (!ok && !cancelled)
		tool_error(title, _("The archive couldn't be changed."), out);
	reload();
}

static char delete_from[PATH_MAX];   /* (the archive asked about) */

/* the selected files' names, for 7-Zip (which takes a folder's name for all that's in it); 0 when they're written */
static int delete_names(void)
{
	int *sel = malloc(sizeof *sel * (size_t)(nrows + 1));
	int n = sel ? ui_list_selected(list, sel, nrows) : 0;
	snprintf(change_list, sizeof change_list, "%s/list-%d", cache_dir(), serial++);
	FILE *f = n ? fopen(change_list, "w") : NULL;
	int bad = !f;
	for (int k = 0; f && k < n; k++)
		bad |= fprintf(f, "%s%s%s\n", cur, *cur ? "/" : "", rows[sel[k]].name) < 0;
	free(sel);
	if (f && fclose(f) != 0)
		bad = 1;
	if (bad) {   /* (a name cut short could be another's) */
		unlink(change_list);
		change_list[0] = 0;
	}
	return bad ? -1 : 0;
}

static void delete_answered(int yes, void *arg)
{
	(void)arg;
	if (!yes || job || !loaded || strcmp(delete_from, arc.file)) {
		unlink(change_list);
		change_list[0] = 0;
		return;
	}
	job = job_run(arc_delete_cmd(&arc, change_list), NULL, NULL, 0, NULL, change_done, _("Delete"));
	if (!job) {
		ui_message(_("Delete"), _("The program that changes this kind of archive couldn't be started."));
		return;
	}
	progress_open(win, _("Delete"), _("Deleting from the archive..."), WAY_NONE, 0, simple_cancel);
	progress_measure(job, BY_READ, file_bytes(arc.file), NULL, arc.file);
	update_ui();
}

void cmd_delete(void)
{
	int sel[2], n;
	if (!loaded || job || !arc_can_change(&arc) || *change_list || !(n = ui_list_selected(list, sel, 2)))
		return;   /* (or asked already) */
	if (delete_names() != 0) {
		ui_message(_("Delete"), _("The archive couldn't be changed."));
		return;
	}
	snprintf(delete_from, sizeof delete_from, "%s", arc.file);
	char t[NAME_MAX + 200];
	if (n == 1)
		snprintf(t, sizeof t, _("Are you sure you want to delete '%s' from the archive?"), rows[sel[0]].name);
	else
		snprintf(t, sizeof t, "%s", _("Are you sure you want to delete these items from the archive?"));
	ui_confirm(_("Delete"), t, "dialog-warning", _("Yes"), _("No"), delete_answered, NULL);
}

/* files and folders added to the folder shown: at the top, as they are (7-Zip stores each from its last part
   on); deeper, through a folder of links laid out as the archive is (it stores names from where it's run) */
static void add_run(char **paths, int n)
{
	if (job || !loaded || !arc_can_change(&arc) || n < 1)
		return;
	char **argv;
	const char *dir = NULL;
	if (*cur) {
		char in[PATH_MAX * 2], top[PATH_MAX];
		snprintf(stage, sizeof stage, "%s/stage-%d", cache_dir(), serial++);
		snprintf(in, sizeof in, "%s/%s", stage, cur);
		int ok = strlen(in) < PATH_MAX && config_make_dirs(in, 0777, 0777) == 0;
		for (int i = 0; ok && i < n; i++) {
			char link[PATH_MAX * 3];
			snprintf(link, sizeof link, "%s/%s", in, path_name(paths[i]));
			ok = symlink(paths[i], link) == 0;
		}
		if (!ok) {
			rm_rf(stage);
			stage[0] = 0;
			ui_message(_("Add"), _("The files couldn't be made ready to add."));
			return;
		}
		snprintf(top, sizeof top, "%s", cur);
		top[strcspn(top, "/")] = 0;   /* (the first folder of the way down: all that's under it) */
		char *names[1] = {top};
		argv = arc_add_cmd(&arc, names, 1);
		dir = stage;
	} else
		argv = arc_add_cmd(&arc, paths, n);
	job = job_run(argv, dir, NULL, 0, ex_line, change_done, _("Add"));
	if (!job) {
		ui_message(_("Add"), _("The program that changes this kind of archive couldn't be started."));
		return;
	}
	progress_open(win, _("Add"), _("Adding to the archive..."), WAY_IN, 0, simple_cancel);
	long long in = tree_bytes(paths, n, NULL);
	if (in >= 0)   /* (and the archive itself: it's written anew) */
		progress_measure(job, BY_READ, in + file_bytes(arc.file), NULL, arc.file);
	update_ui();
}

static char **adding, add_to[PATH_MAX], add_in[PATH_MAX];   /* (asked about: the paths, the archive and its folder) */
static int nadding;

static void add_answered(int yes, void *arg)
{
	(void)arg;
	if (yes && !strcmp(add_to, arc.file) && !strcmp(add_in, cur))
		add_run(adding, nadding);
	xsel_free_paths(adding, nadding);
	adding = NULL, nadding = 0;
}

static void add_paths(char **paths, int n)
{
	int there = 0;
	for (int i = 0; i < n; i++)
		for (int k = 0; k < nrows; k++)
			there += !strcmp(rows[k].name, path_name(paths[i]));
	if (!there) {
		add_run(paths, n);
		return;
	}
	if (adding || !(adding = calloc((size_t)n, sizeof *adding)))
		return;
	for (int i = 0; i < n; i++)
		if ((adding[nadding] = strdup(paths[i])))
			nadding++;
	snprintf(add_to, sizeof add_to, "%s", arc.file);
	snprintf(add_in, sizeof add_in, "%s", cur);
	char t[300];
	snprintf(t, sizeof t, P_("%d file is already in the folder.\nDo you want to replace it?",
	                         "%d files are already in the folder.\nDo you want to replace them?", there), there);
	ui_confirm(_("Add"), t, "dialog-question", _("Replace"), _("Cancel"), add_answered, NULL);
}

static void add_picked(const char *path)
{
	char p[PATH_MAX], *v[1] = {p};
	snprintf(p, sizeof p, "%s", path);
	add_paths(v, 1);
}

/* ---------- drag and drop: out of the archive (extracted to where it's dropped), into it (added) ---------- */

static char drag_dir[PATH_MAX];
static int dragging;

static void drag_extracted(int ok)
{
	(void)ok;
}

/* the target asks for the files: they have to be there now */
void drag_wanted(void)
{
	if (dragging && job)
		job_wait(&job, 120000);
}

static void drag_finished(void)
{
	dragging = 0;
	update_ui();
}

void list_drag(Widget *w, int x_root, int y_root)
{
	(void)w, (void)x_root, (void)y_root;
	if (!loaded || job || dragging)
		return;
	if (arc.has_enc && !*arc.password) {   /* (a drag can't wait for it: asked for now, then dragged again) */
		ask_password(0, NULL, NULL);
		return;
	}
	int *sel = malloc(sizeof *sel * (size_t)(nrows + 1));
	int n = sel ? ui_list_selected(list, sel, nrows) : 0;
	char **paths = calloc((size_t)n + 1, sizeof *paths);
	snprintf(drag_dir, sizeof drag_dir, "%s/drag-%d", cache_dir(), serial++);
	int ok = n > 0 && paths != NULL;
	for (int i = 0; ok && i < n; i++)
		ok = asprintf(&paths[i], "%s/%s", drag_dir, rows[sel[i]].name) >= 0;
	/* they come out while the drag goes on (no window in its way: it has the pointer), and are waited for when
	   it's dropped; a password would have to be asked for now, so it's asked for, and the drag is made again */
	if (ok && xsel_drag(paths, n, drag_finished) == 0) {
		dragging = 1;
		ex_quiet = 1;
		extract(sel, n, drag_dir, 0, drag_extracted);
		ex_quiet = 0;
	}
	for (int i = 0; paths && i < n; i++)
		free(paths[i]);
	free(paths);
	free(sel);
}

int drop_over(int x, int y, char *dir, size_t n)
{
	(void)x, (void)y;
	char **v;
	if (!loaded || job || !arc_can_change(&arc) || xsel_dragging(&v))   /* (not its own files back in) */
		return 0;
	snprintf(dir, n, "%s", arc.file);
	return 1;
}

void drop_leave(void)
{
}

int drop_files(char **paths, int n, const char *dir, int move)
{
	(void)dir, (void)move;
	add_paths(paths, n);
	return 0;
}

void clip_lost(void)
{
}

void cmd_add(int folder)
{
	if (!loaded || job || !arc_can_change(&arc))
		return;
	char dir[PATH_MAX];
	snprintf(dir, sizeof dir, "%s", arc.file);
	char *s = strrchr(dir, '/');
	if (s && s != dir)
		*s = 0;
	if (folder)
		folder_browse(win, dir, add_picked);
	else
		file_browse(win, dir, NULL, "text-x-generic", add_picked);
}
