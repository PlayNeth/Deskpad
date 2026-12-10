/* Which program opens what: the installed programs (.desktop files), the file types they open, and the
 * defaults in mimeapps.list, the file xdg-open, file managers and browsers all read (the freedesktop "MIME
 * applications" spec). Also the terminal (xdg-terminals.list, as xdg-terminal-exec reads it). */
#ifndef DESKPAD_MIME_H
#define DESKPAD_MIME_H

#include <stddef.h>

typedef struct {
	char *id;          /* "firefox.desktop" (a subfolder's: "kde-dolphin.desktop") */
	char *name;        /* in the user's language */
	char *exec, *icon, *categories;
	char **types;      /* the MIME types it says it opens */
	int ntypes;
	int hidden;        /* NoDisplay: not shown in menus (still a choice for types it opens) */
	int terminal;
} MimeApp;

/* the installed programs, by name; read once (mime_reload: again) */
int mime_apps(const MimeApp *const **out);
void mime_reload(void);
const MimeApp *mime_app(const char *id);
int mime_opens(const MimeApp *a, const char *type);

/* the program a type opens with: the defaults (mimeapps.list's), else the first program that says it opens it */
const MimeApp *mime_default(const char *type);
/* makes it the default for these types (in ~/.config/mimeapps.list); 0 on success */
int mime_set_default(const char *const *types, int n, const char *id);
/* the defaults that point at programs no longer installed: how many; mime_clean_broken() takes them out */
int mime_broken(char *example, size_t n);
int mime_clean_broken(void);

/* every type some program opens (sorted, kept here); and what a type is, in the user's language
   ("PNG image"), and its usual extension ("png"; "" when it has none) */
int mime_all_types(const char *const **out);
const char *mime_describe(const char *type);
const char *mime_comment(const char *type);   /* (the same; NULL when shared-mime-info has none) */
const char *mime_extension(const char *type);

/* starts a program with files (Exec's field codes: %f once per file, %F all at once; Terminal= in the
   chosen terminal); 0 when started, -1 when its command isn't there */
int mime_launch(const MimeApp *a, const char *const *files, int n);
/* a program of one's own for a type ("java -jar"): ~/.local/share/applications/deskpad-*.desktop, hidden
   from menus; its desktop id in id (0 on success) */
int mime_add_command(const char *type, const char *command, char *id, size_t n);

/* the terminal: the chosen one (its desktop id; "" for none), and the command to start it (the chosen one's,
   else $TERMINAL, else xterm) */
void mime_terminal_id(char *out, size_t n);
int mime_set_terminal(const char *id);   /* "" goes back to automatic */
void mime_terminal(char *out, size_t n);

#endif
