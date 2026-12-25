/* Browse...: a file from anywhere, in a small dialog (common/browse.c) */
#ifndef DESKPAD_BROWSE_H
#define DESKPAD_BROWSE_H

#include "ui.h"

/* Browse... for a file of these extensions (".png", ..., NULL; NULL: any file), starting at a file's folder or a
   folder (else home); picked(its path) when one's opened. One at a time; closed with its owner
   (file_browse_close). */
void file_browse(UiWindow *owner, const char *start, const char *const *exts, const char *icon,
                 void (*picked)(const char *path));
/* Browse for Folder: the folders alone; picked(the one chosen in the list, else the one shown) */
void folder_browse(UiWindow *owner, const char *start, void (*picked)(const char *path));
void file_browse_close(UiWindow *owner);
int file_dialog_open(void);   /* (Browse or Save As is up: another can't be started) */
/* Save As...: a folder to look in (or a file's), a name to start with, the kinds to save as (their names, as "Text
   Documents (*.txt)", and extensions, as ".txt"; "" for any), the one chosen first; saved(the path, the kind) once a
   name's given (a missing extension added; replacing a file asked first) */
void file_save_as(UiWindow *owner, const char *start, const char *name, const char *const *types,
                  const char *const *exts, int ntypes, int type, void (*saved)(const char *path, int type));
/* optional custom window title for the next file_browse / folder_browse / file_save_as call */
void file_dialog_set_title(const char *title);
/* the next file_browse lets several be chosen: picked's called for each, in the list's order */
void file_dialog_set_many(void);
/* ...and, with no owner of the caller's own, another program's window (its X id) for it to stay over */
void file_dialog_set_parent(unsigned long xwin);
int file_has_ext(const char *name, const char *const *exts);
int file_trash(const char *path);   /* (to the Recycle Bin, as the dialogs' Delete does: 0 on success) */
/* a choice of the caller's own under the type in the next Save As (Notepad's Encoding: its label, the items, the one
   chosen first); file_dialog_choice() then says which was chosen (in the saved callback, or after) */
void file_dialog_set_choice(const char *label, const char *const *items, int n, int value);
int file_dialog_choice(void);

#endif
