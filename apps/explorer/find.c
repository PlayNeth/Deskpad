/* The Explorer window's search box, its results in the list's place, and Quick access. */
#include "window.h"
#include "recent.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void search_refresh(void *arg);

/* the search's results as entries of their own (the ones gone since, deleted or moved, dropped) */
int search_list(Entry **out)
{
	Entry *e = calloc((size_t)(nsres ? nsres : 1), sizeof *e);
	if (!e) {
		errno = ENOMEM;
		return -1;
	}
	int n = 0, w = 0;
	for (int i = 0; i < nsres; i++) {
		struct stat st;
		if (lstat(sres[i].path, &st) != 0) {   /* (gone: off the results too) */
			free(sres[i].name);
			free(sres[i].path);
			continue;
		}
		sres[w++] = sres[i];
		Entry *x = &e[n];
		*x = sres[i];
		x->name = strdup(sres[i].name);
		x->path = strdup(sres[i].path);
		if (!x->name || !x->path) {
			free(x->name), free(x->path);
			continue;
		}
		n++;
	}
	nsres = w;
	*out = e;
	return n;
}

/* ---------- searching ---------- */

void search_hint_set(void)
{
	if (!sbox)
		return;
	snprintf(search_hint, sizeof search_hint, _("Search %s"), in_computer ? _("My Computer") : folder_name_of(cwd));
	sbox->hint = search_hint;
	sbox->disabled = in_computer || in_trash;   /* (files are searched for in folders) */
	ui_damage(sbox);
}

static void search_free(void)
{
	fs_free(sres, nsres);
	sres = NULL;
	nsres = csres = 0;
}

/* back to the folder itself (reload: shown again now; not when another is about to be) */
void search_end(int reload)
{
	search_stop();
	ui_timer_cancel(search_refresh, NULL);
	search_pending = 0;
	search_free();
	in_search = 0;
	if (in_quick) {   /* (the address again: the folder's) */
		in_quick = 0;
		ui_set_text(addr, in_computer ? _("My Computer") : cwd);
		search_hint_set();
	}
	if (sbox && *sbox->text) {
		ui_set_text(sbox, "");
		ui_damage(sbox);
	}
	set_columns(in_computer ? 2 : in_trash ? 1 : 0);
	set_title();
	if (reload) {
		list->scroll = list->hscroll = 0;
		load(0);
	}
}

static void search_refresh(void *arg)
{
	(void)arg;
	search_pending = 0;
	if (in_search)
		load(1);
}

/* results came in (or the search ended): to the list, a few times a second at most */
static void search_found(void)
{
	char **paths;
	int n = search_take(&paths);
	if (!in_search) {   /* (a search ended meanwhile: nothing to show them in) */
		for (int i = 0; i < n; i++)
			free(paths[i]);
		free(paths);
		return;
	}
	for (int i = 0; i < n; i++) {
		struct stat st, lst;
		int ok = lstat(paths[i], &lst) == 0;
		if (ok && stat(paths[i], &st) != 0)
			st = lst;
		if (ok && nsres == csres) {
			int c = csres ? csres * 2 : 256;
			Entry *ne = realloc(sres, (size_t)c * sizeof *ne);
			if (ne)
				sres = ne, csres = c;
		}
		const char *b = strrchr(paths[i], '/');
		char *name = ok && nsres < csres ? strdup(b ? b + 1 : paths[i]) : NULL;
		if (!name) {
			free(paths[i]);
			continue;
		}
		Entry *x = &sres[nsres++];
		memset(x, 0, sizeof *x);
		x->name = name;
		x->path = paths[i];
		x->dir = S_ISDIR(st.st_mode);
		x->link = S_ISLNK(lst.st_mode);
		x->hidden = name[0] == '.';
		x->size = x->dir ? 0 : st.st_size;
		x->mtime = st.st_mtime;
		fs_describe(x->path, x->dir, x);
	}
	free(paths);
	if (n && !search_pending) {   /* (the list again in a moment, the ones after these with it; not put off for ever) */
		search_pending = 1;
		ui_timer(150, search_refresh, NULL);
	} else if (!n)
		update_status();   /* (done: "Searching..." no more) */
}

/* the box's words, looked for in the folder and under it (a new search each time they change) */
void search_go(void)
{
	const char *q = sbox->text;
	while (*q == ' ')
		q++;
	if (in_quick)   /* (typed in Quick access: the folder it was opened from is searched) */
		search_end(0);
	if (!*q || in_computer || in_trash) {
		if (in_search)
			search_end(1);
		return;
	}
	if (renaming >= 0)
		rename_edit->on_escape(rename_edit);
	ui_timer_cancel(search_refresh, NULL);
	search_pending = 0;
	search_free();
	in_search = 1;
	set_columns(3);
	set_title();
	search_start(cwd, q, show_hidden, search_found);
	list->scroll = list->hscroll = 0;
	load(0);
}

static void search_later(void *arg)
{
	(void)arg;
	search_go();
}

void search_typed(Widget *wd)   /* (as it's typed: once the typing pauses) */
{
	(void)wd;
	ui_timer_cancel(search_later, NULL);
	ui_timer(300, search_later, NULL);
}

void search_enter(Widget *wd)
{
	(void)wd;
	ui_timer_cancel(search_later, NULL);
	search_go();
}

void search_escape(Widget *wd)
{
	(void)wd;
	ui_timer_cancel(search_later, NULL);
	if (in_search)
		search_end(1);
	else
		ui_set_text(sbox, "");
	win->focus = list;
	ui_redraw(win);
}

/* Quick access, as Windows 10 opens it: its folders, then what was opened lately (newest first) */
static void entry_add(const char *path)
{
	struct stat st, lst;
	if (lstat(path, &lst) != 0)
		return;
	if (stat(path, &st) != 0)
		st = lst;
	if (nsres == csres) {
		int c = csres ? csres * 2 : 64;
		Entry *ne = realloc(sres, (size_t)c * sizeof *ne);
		if (!ne)
			return;
		sres = ne, csres = c;
	}
	const char *b = strrchr(path, '/');
	Entry *x = &sres[nsres];
	memset(x, 0, sizeof *x);
	x->name = strdup(b && b[1] ? b + 1 : path);
	x->path = strdup(path);
	if (!x->name || !x->path) {
		free(x->name), free(x->path);
		return;
	}
	x->dir = S_ISDIR(st.st_mode);
	x->link = S_ISLNK(lst.st_mode);
	x->size = x->dir ? 0 : st.st_size;
	x->mtime = st.st_mtime;
	fs_describe(x->path, x->dir, x);
	nsres++;
}

void quick_show(void)
{
	if (renaming >= 0)
		rename_edit->on_escape(rename_edit);
	if (in_search)
		search_end(0);
	ui_timer_cancel(search_later, NULL);
	const char *pins[64];
	int np = tree_pins(pins, 64);
	for (int i = 0; i < np; i++)
		entry_add(pins[i]);
	Recent rec[20];
	int nr = recent_list(rec, 20);
	for (int i = 0; i < nr; i++)
		entry_add(rec[i].path);
	in_search = in_quick = 1;
	set_columns(3);
	set_title();
	ui_set_text(addr, _("Quick access"));
	ui_set_text(sbox, "");
	sbox->disabled = 1;
	ui_damage(sbox);
	if (show_tree)
		tree_show_quick();
	list->scroll = list->hscroll = 0;
	load(0);
}
