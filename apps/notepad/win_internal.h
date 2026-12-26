/* What the files of Notepad's windows (main.c, docs.c, tabs.c, menus.c, session.c) share with each other; notepad.h is
 * what all of Notepad's do. */
#ifndef DESKPAD_NOTEPAD_WIN_INTERNAL_H
#define DESKPAD_NOTEPAD_WIN_INTERNAL_H

#include "notepad.h"
#include <limits.h>

typedef struct Win {
	UiWindow *uw;
	Widget *menubar, *tabs, *status;
	View *view;
	Dev *dev;
	Doc *docs, *cur;
	int tab_hover, tab_x_hover, tab_pressed;
	struct Win *next;
} Win;

/* the settings (every window's) */
struct NotepadSettings {
	char family[128];
	int bold, italic, size, zoom, wrap, status, restore, proof;
};

/* a save waiting to be told whether the characters its encoding hasn't may go */
struct Lossy { Win *w; Doc *d; void (*cb)(int ok); char path[PATH_MAX]; int enc; };

enum {
	M_NEW = 1, M_NEW_WIN, M_OPEN, M_SAVE, M_SAVE_AS, M_SAVE_ALL, M_CLOSE_TAB, M_CLOSE_WIN, M_EXIT,
	M_UNDO, M_REDO, M_CUT, M_COPY, M_PASTE, M_DELETE, M_FIND, M_FIND_NEXT, M_FIND_PREV, M_REPLACE, M_GOTO,
	M_SELECT_ALL, M_TIME,
	M_WRAP, M_FONT, M_EOL, M_ENC = M_EOL + 3,
	M_ZOOM_IN = M_ENC + NENC, M_ZOOM_OUT, M_ZOOM_RESET, M_STATUS, M_RESTORE, M_ABOUT,
	M_REOPEN, M_DEV = M_REOPEN + NENC, M_TEMPLATE, M_OPEN_FOLDER, M_SIDE, M_PANE, M_COMPILE, M_BUILD, M_RUN, M_STOP,
	M_NEXT_ERR, M_PREV_ERR, M_BUILD_SETTINGS, M_COLORS, M_THEME, M_LANG = M_THEME + NTHEME,
};

#define DEV_ON() dev_panel_on(-1)

extern Win *wins, *last_used, *menu_win;
extern struct NotepadSettings cfg;
extern int session_dirty;   /* (something changed since the tabs were last kept) */
extern int quitting;
extern int exiting;         /* (File > Exit: every window in turn) */

/* main.c */
Win *win_new(void);
Win *win_of(UiWindow *uw);
void win_layout(UiWindow *uw);
void win_update(Win *w);   /* (its title, its tabs and its status bar) */
void doc_show(Win *w, Doc *d);
void tab_close(Win *w, Doc *d);
void win_close(UiWindow *uw);
void win_close_asked(UiWindow *uw);
void win_destroy(Win *w);
void win_save_settings(void);
void font_reload(void);

/* docs.c */
extern Win *saving_win;    /* (Save As: whose, and what's called once it's saved) */
extern Doc *saving_doc;
extern void (*after_save)(int ok);
extern Doc *saved_doc;     /* (the one the callback of a save is about) */
extern struct Lossy lossy;
const char *doc_name(const Doc *d, char *buf, size_t n);
Doc *doc_new(void);
void doc_free(Doc *d);
void doc_add(Win *w, Doc *d, int after_current);
Doc *doc_untitled(Win *w);
void path_whole(const char *path, char out[PATH_MAX]);
void error_box(const char *path, const char *why);
void format_time_date(char *out, size_t n);
void doc_show_new(Win *w, Doc *d);   /* (a tab of its own, in place of an empty Untitled shown) */
void open_path(Win *w, const char *path);
int write_doc(Doc *d);
void doc_save(Win *w, Doc *d, void (*cb)(int ok));
void doc_save_as(Win *w, Doc *d, void (*cb)(int ok));

/* tabs.c */
extern const Doc *count_of;   /* (the one whose characters were counted last) */
void draw_tabs(Widget *wd, Surface *s);
int tabs_event(Widget *wd, XEvent *e);
void draw_status(Widget *wd, Surface *s);

/* menus.c */
void command(Win *w, int id);
void on_zoom(View *v, int steps);
void context_menu(View *v, int x_root, int y_root);
void menubar_clicked(Widget *wd);
int on_key(UiWindow *uw, KeySym sym, unsigned state);
void proof_news(void);
void proof_kept(int kinds);

/* session.c */
int session_save(void);
void session_restore(void);
void session_tick(void *arg);

#endif
