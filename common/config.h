/* Settings files: INI-style ([section], key = value, # comments), read and rewritten in place so the
 * user's own comments and order survive a save. */
#ifndef DESKPAD_CONFIG_H
#define DESKPAD_CONFIG_H

#include <limits.h>
#include <stddef.h>
#include <stdio.h>

typedef struct Config Config;

/* ~/.config/deskpad/<file> (or $XDG_CONFIG_HOME's) */
void config_path(char *out, size_t n, const char *file);
/* ~/.local/state/deskpad/<file> (or $XDG_STATE_HOME's): what a program remembers by itself, rather than what's set */
void config_state_path(char *out, size_t n, const char *file);
/* any of the user's settings files: $XDG_CONFIG_HOME/<sub> when that's set (and absolute, as the spec has it),
   else ~/.config/<sub>; sub "": the folder itself */
void config_user_file(char *out, size_t n, const char *sub);
/* the same of what programs keep for the user ($XDG_DATA_HOME, ~/.local/share), and of what can be made again
   ($XDG_CACHE_HOME, ~/.cache) */
void config_data_path(char *out, size_t n, const char *sub);
void config_cache_path(char *out, size_t n, const char *sub);
/* <sub> in each of the data folders, the user's own first, then $XDG_DATA_DIRS': how many */
int config_data_dirs(char (*out)[512], int max, const char *sub);

/* one of the user's folders from user-dirs.dirs (key: "DOCUMENTS", "TEMPLATES"...), else ~/<fallback>; 0 when
   there's none (set to the home folder itself: the XDG way of turning one off) */
int config_user_dir(const char *key, const char *fallback, char *out, size_t n);

/* a program found in $PATH (or, given with a '/', that one): 1 */
int config_in_path(const char *prog);

/* a folder made, with those above it that aren't there yet (theirs: `above`): 0 when it's there afterwards */
int config_make_dirs(const char *path, unsigned above, unsigned mode);
/* the folders a file is to go in */
void config_make_dirs_for(const char *file, unsigned mode);

/* a whole (text) file, up to max bytes of it, with a 0 after: malloc'd; NULL when it can't be read */
char *config_read_text(const char *path, size_t max);

/* never NULL: a missing file is an empty config; one that's there and couldn't be read (a failing disk) is too, but
   config_save won't put it in the file's place */
Config *config_load(const char *path);
void config_free(Config *c);
const char *config_get(const Config *c, const char *section, const char *key, const char *fallback);
int config_bool(const Config *c, const char *section, const char *key, int fallback);
int config_int(const Config *c, const char *section, const char *key, int fallback);
void config_set(Config *c, const char *section, const char *key, const char *value);
void config_set_bool(Config *c, const char *section, const char *key, int value);
void config_set_int(Config *c, const char *section, const char *key, int value);
int config_save(const Config *c, const char *path);   /* 0 on success (folders made as needed) */
char *config_escaped(const char *value);   /* (as config_save writes it, for a file written otherwise: malloc'd) */
/* a plain list (a history, what's pinned) saved the same safe way: 0 on success */
int config_save_lines(const char *path, char *const *lines, int n);
/* any other small file saved so: written beside it, then renamed over it (a crash or a full disk never leaves half a
   file, or none), with the permissions it had; the folders it's in made as needed. save_open, what's written to f,
   save_close: 0 on success (else the old one's still there, and errno says why) */
typedef struct {
	FILE *f;
	char path[PATH_MAX], tmp[PATH_MAX + 32];
} Saving;
int save_open(Saving *s, const char *path);
int save_close(Saving *s);
int save_text(const char *path, const char *text, size_t n);
/* a section's keys that start with `prefix` (what follows it, in the file's order) */
int config_keys(const Config *c, const char *section, const char *prefix, char out[][64], int max);
void config_unset(Config *c, const char *section, const char *key);   /* (every line of it) */
/* the sections that have keys, in the file's order (pointers into the config) */
int config_sections(const Config *c, const char **out, int max);

#endif
