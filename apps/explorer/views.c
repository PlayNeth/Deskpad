/* Explorer: each folder keeps its own view. The view and the order chosen in a folder (icons, a list, details...
 * by name, by date...) are remembered for it, the last four hundred folders', in ~/.config/deskpad/folder-views;
 * a folder never set shows as the last one chosen anywhere did. */
#define _GNU_SOURCE
#include "config.h"
#include "explorer.h"
#include "ui.h"
#include "window.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_VIEWS = 400 };

typedef struct { char *dir; int view, sort, desc; } FolderView;

static FolderView *views;   /* the oldest first */
static int nviews, loaded;
int default_view, default_sort, default_desc;

static void file_path(char *out, size_t n)
{
	config_path(out, n, "folder-views");
}

static void read_all(void)
{
	char path[1024], line[PATH_MAX + 64];
	if (loaded)
		return;
	loaded = 1;
	views = calloc(MAX_VIEWS, sizeof *views);
	file_path(path, sizeof path);
	FILE *f = views ? fopen(path, "r") : NULL;
	while (f && nviews < MAX_VIEWS && fgets(line, sizeof line, f)) {
		int v, s, d;
		char *tab = strchr(line, '\t');
		line[strcspn(line, "\n")] = 0;
		if (!tab || sscanf(line, "%d %d %d", &v, &s, &d) != 3 || v < UI_VIEW_ICONS || v > UI_VIEW_THUMBS || s < SORT_NAME ||
		    s > SORT_DATE || !(views[nviews].dir = strdup(tab + 1)))
			continue;
		views[nviews].view = v, views[nviews].sort = s, views[nviews++].desc = d != 0;
	}
	if (f)
		fclose(f);
}

static int find(const char *dir)
{
	for (int i = nviews - 1; i >= 0; i--)
		if (!strcmp(views[i].dir, dir))
			return i;
	return -1;
}

/* a folder being gone into: its own view, or the usual one */
void views_recall(const char *dir)
{
	read_all();
	int i = views ? find(dir) : -1;
	view = i >= 0 ? views[i].view : default_view;
	sort_by = i >= 0 ? views[i].sort : default_sort;
	sort_desc = i >= 0 ? views[i].desc : default_desc;
}

/* the view was changed here: this folder's from now on, and the usual one for those never set */
void views_store(const char *dir)
{
	char path[1024];
	default_view = view, default_sort = sort_by, default_desc = sort_desc;
	read_all();
	if (!views || !*dir)
		return;
	int i = find(dir);
	char *name = i >= 0 ? views[i].dir : strdup(dir);
	if (!name)
		return;
	if (i >= 0)   /* (to the end: the newest) */
		memmove(&views[i], &views[i + 1], (size_t)(--nviews - i) * sizeof *views);
	else if (nviews == MAX_VIEWS) {
		free(views[0].dir);
		memmove(&views[0], &views[1], (size_t)--nviews * sizeof *views);
	}
	views[nviews++] = (FolderView){name, view, sort_by, sort_desc};
	file_path(path, sizeof path);
	char tmp[1100];
	snprintf(tmp, sizeof tmp, "%s.new", path);
	FILE *f = fopen(tmp, "w");
	if (!f)
		return;
	for (int k = 0; k < nviews; k++)
		if (!strchr(views[k].dir, '\n'))
			fprintf(f, "%d %d %d\t%s\n", views[k].view, views[k].sort, views[k].desc, views[k].dir);
	if (fclose(f) == 0)
		rename(tmp, path);
	else
		remove(tmp);
}
