/* What was opened lately: GTK's recently-used.xbel (what GTK programs, Explorer and the Start menu note), the
 * files still there, newest first. The Start menu's Documents and Explorer's Quick access show them. */
#ifndef DESKPAD_RECENT_H
#define DESKPAD_RECENT_H

typedef struct { char path[2048], when[40]; } Recent;   /* (when: ISO 8601, as the file has it) */

int recent_list(Recent *out, int max);   /* how many (at most max) */
/* the ones a program opened (its command's file name, as its desktop file's Exec starts: "deskpad-notepad") */
int recent_list_for(const char *bin, Recent *out, int max);
/* a file opened or saved by a program (its name and its command, as GTK notes them: "Notepad", "deskpad-notepad
   %u"): in the list, newest */
void recent_note(const char *path, const char *app, const char *exec);

/* the folders gone to lately (Explorer's, and the file dialogs': their History tabs), newest first, in
   ~/.local/share/deskpad/explorer-history; out's strings are malloc'd (free each) */
#define FOLDER_HISTORY_MAX 40
int folder_history(char **out, int max);
void folder_history_note(const char *path);   /* (gone to: first) */

#endif
