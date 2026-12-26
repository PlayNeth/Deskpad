/* Explorer: Edit > Undo. What was last done to files is kept, the last thirty-two things, and taken back in turn:
 * a rename (the old name again, of all that were renamed together), a move (back where the files were), a copy (the
 * copies to the Trash), a delete (out of the Trash, back where they were) and a new folder or file (to the Trash). Only
 * what can be taken back exactly is kept: files copied or moved over others, or given another name on the way because
 * theirs was taken, aren't. Deleting for good can't be undone, as it says. The desktop keeps its own the same way (it's a program
 * of its own: what's done in a window is undone there, what's done on the desktop, on the desktop). */
#define _GNU_SOURCE
#include "explorer.h"
#include "i18n.h"
#include "ui.h"
#include "window.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { MAX_UNDO = 32 };

typedef struct {
	int kind, n;
	char **from, **to;   /* each file: where it was (NULL: it wasn't), where it is */
} Undo;

void (*undo_reload)(void);   /* what shows the files again after (the desktop's own; NULL: the window's) */
void (*undo_renamed)(const char *was, const char *is);   /* (told of each that has its old name again; or NULL) */

static Undo stack[MAX_UNDO];
static Undo pending;    /* what's being noted, between undo_begin and undo_end */
static Undo moving;     /* a copy or a move that's still going: kept apart, so what's done meanwhile doesn't lose it */
static int depth, building;

static void drop(Undo *u)
{
	for (int i = 0; i < u->n; i++) {
		free(u->from ? u->from[i] : NULL);
		free(u->to ? u->to[i] : NULL);
	}
	free(u->from), free(u->to);
	*u = (Undo){0};
}

/* onto the stack (the oldest forgotten when it's full); nothing, when there's nothing in it */
static void push(Undo *u)
{
	if (!u->n) {
		drop(u);
		return;
	}
	if (depth == MAX_UNDO) {
		drop(&stack[0]);
		memmove(stack, stack + 1, (MAX_UNDO - 1) * sizeof *stack);
		depth--;
	}
	stack[depth++] = *u;
	*u = (Undo){0};
}

void undo_begin(int kind)
{
	drop(&pending);
	pending.kind = kind;
	building = 1;
}

void undo_add(const char *from, const char *to)
{
	Undo *u = &pending;
	if (!building || !to || (from && !strcmp(from, to)))   /* (it stayed where it was: nothing to take back) */
		return;
	char **f = realloc(u->from, (size_t)(u->n + 1) * sizeof *f);
	if (f)
		u->from = f;
	char **t = realloc(u->to, (size_t)(u->n + 1) * sizeof *t);
	if (t)
		u->to = t;
	if (!f || !t)
		return;
	u->from[u->n] = from ? strdup(from) : NULL;
	u->to[u->n] = strdup(to);
	if ((from && !u->from[u->n]) || !u->to[u->n]) {
		free(u->from[u->n]), free(u->to[u->n]);
		return;
	}
	u->n++;
}

void undo_end(void)
{
	building = 0;
	push(&pending);
}

void undo_note(int kind, const char *from, const char *to)
{
	undo_begin(kind);
	undo_add(from, to);
	undo_end();
}

/* a copy or a move about to begin: each file that will have its own name in dir, with none there now (what the
 * transfer does with the others is asked as it goes, and isn't known here). A move to another disk isn't kept:
 * taking it back would be a copy the other way, not a rename. */
void undo_transfer(char **paths, int n, const char *dir, int move)
{
	struct stat there, st;
	int there_ok = stat(dir, &there) == 0;
	undo_begin(move ? UNDO_MOVE : UNDO_COPY);
	for (int i = 0; i < n; i++) {
		const char *base = strrchr(paths[i], '/');
		char to[PATH_MAX];
		if (!base || ((size_t)(base - paths[i]) == strlen(dir) && !strncmp(paths[i], dir, strlen(dir))))
			continue;   /* (within its own folder: a copy under another name) */
		if (move && (!there_ok || lstat(paths[i], &st) != 0 || st.st_dev != there.st_dev))
			continue;
		if (snprintf(to, sizeof to, "%s%s", strcmp(dir, "/") ? dir : "", base) >= (int)sizeof to || lstat(to, &st) == 0)
			continue;
		int first = 1;   /* (two of one name, from a search: the second gets another) */
		for (int k = 0; k < pending.n && first && strncmp(paths[i], paths[0], (size_t)(base - paths[i]) + 1); k++)
			first = strcmp(pending.to[k], to) != 0;
		if (first)
			undo_add(paths[i], to);
	}
	building = 0;
	drop(&moving);   /* (waiting for the transfer's end) */
	moving = pending;
	pending = (Undo){0};
}

/* ...and done: what did arrive is what can be taken back */
void undo_transfer_done(void)
{
	Undo *u = &moving;
	int k = 0;
	for (int i = 0; i < u->n; i++) {
		struct stat st;
		int there = lstat(u->to[i], &st) == 0, left = lstat(u->from[i], &st) != 0;
		if (there && (u->kind == UNDO_COPY || left)) {
			u->from[k] = u->from[i], u->to[k] = u->to[i];
			k++;
		} else
			free(u->from[i]), free(u->to[i]);
	}
	u->n = k;
	push(u);
}

/* what Undo would take back, as the menu says it (NULL: nothing) */
const char *undo_label(void)
{
	if (!depth)
		return NULL;
	switch (stack[depth - 1].kind) {
	case UNDO_RENAME: return _("Undo Rename");
	case UNDO_MOVE: return _("Undo Move");
	case UNDO_COPY: return _("Undo Copy");
	case UNDO_DELETE: return _("Undo Delete");
	default: return _("Undo New");
	}
}

void undo_do(void)
{
	if (!depth || fs_busy())
		return;
	Undo u = stack[--depth];
	int failed = 0;
	for (int i = u.n - 1; i >= 0; i--) {
		struct stat st;
		switch (u.kind) {
		case UNDO_RENAME:
		case UNDO_MOVE:   /* (back, unless something has its old place by now) */
			if (fs_rename(u.to[i], u.from[i]) != 0)
				failed = 1;
			else if (undo_renamed)
				undo_renamed(u.to[i], u.from[i]);
			break;
		case UNDO_DELETE: failed |= fs_restore(u.to[i]) != 0; break;
		default:   /* a copy, or something new: to the Trash (an empty new folder simply goes) */
			if (lstat(u.to[i], &st) != 0)
				break;
			if (!(u.kind == UNDO_NEW && rmdir(u.to[i]) == 0))
				failed |= fs_trash(u.to[i]) != 0;
			break;
		}
	}
	drop(&u);
	if (undo_reload)
		undo_reload();
	else
		load(1);
	if (failed)
		ui_message(_("Explorer"), _("Some of it couldn't be undone: a file has been moved or changed since, or "
		                            "another has taken its place."));
}
