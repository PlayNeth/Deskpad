/* What the files of the archive's window (main.c, extract.c, edit.c, newarc.c) share with each other; archive.h is
 * the whole program's. */
#ifndef DESKPAD_ARCHIVE_WINDOW_H
#define DESKPAD_ARCHIVE_WINDOW_H

#include "archive.h"
#include "util.h"

typedef struct {
	char *name;
	int dir, enc;
	long long size, packed;
	time_t mtime;
	const char *desc, *icon;
} Row;

extern UiWindow *win;
extern Widget *menubar, *tool[5], *up_btn, *addr, *list, *status;
extern Archive arc;
extern int loaded;
extern char cur[PATH_MAX];
extern Row *rows;
extern int nrows, sort_col, sort_desc;
extern Job *job;
extern int serial;
extern int batch;
extern int ex_quiet;
extern UiWindow *xd;
extern int xd_accepted;
extern UiWindow *nd;

/* main.c */
void rm_rf(const char *path);
const char *cache_dir(void);
void quit(void);
void show_in_explorer(const char *dir);
void tool_error(const char *title, const char *what, const char *out);
void update_ui(void);
void show_folder(const char *path);
void ask_password(int wrong, void (*then)(void), void (*cancelled)(void));
void load(const char *file, void (*after)(int ok));
void reload(void);

/* extract.c */
void ex_cancel(void);
void ex_abandon(void);
void ex_line(const char *line, void *arg);
void extract(const int *sel, int n, const char *dest, int show, void (*after)(int ok));
void xd_gone(UiWindow *uw);
void extract_dialog(const char *dest, int with_sel, void (*go)(const char *dest, int selected, int show));
void default_dest(const char *file, char *out, size_t n);
void cmd_extract(void);
void cmd_open(void);
void cmd_up(void);

/* edit.c */
void simple_cancel(void);
void cmd_test(void);
void cmd_delete(void);
void drag_wanted(void);
void list_drag(Widget *w, int x_root, int y_root);
int drop_over(int x, int y, char *dir, size_t n);
void drop_leave(void);
int drop_files(char **paths, int n, const char *dir, int move);
void clip_lost(void);
void cmd_add(int folder);

/* newarc.c */
void new_dialog(char *const *paths, int n);
long long tree_bytes(char *const *paths, int n, int *count);   /* of all the files in them (-1: too many to go through) */

#endif
