/* What the files of the desktop's icons (desktop.c, desktop_*.c) share with each other. */
#ifndef DESKPAD_EXPLORER_DESKTOP_INTERNAL_H
#define DESKPAD_EXPLORER_DESKTOP_INTERNAL_H

#include "explorer.h"
#include <limits.h>

#define CELL_W 76
#define CELL_H 74
#define ICON 32
#define LABEL_W 72
#define MAX_ITEMS 1024

enum { D_DOCS, D_COMPUTER, D_TRASH, D_FILE };

typedef struct {
	int kind;
	char name[NAME_MAX + 1];   /* (a file's name; the special ones: "::documents" and the like) */
	char label[512], icon[512], type[128];
	int dir, shortcut, launcher, app;   /* (app: a launcher that starts a program: files can be dropped on it) */
	int exe;                   /* (a Windows program: its own icon, read in the background) */
	char exe_at[512];          /* (a shortcut whose icon is one's: where that is) */
	off_t size;
	time_t mtime;
	int x, y;                  /* (its cell's top left, in the window) */
	int placed, sel;
} Item;

struct DeskCfg { int icons, docs, computer, trash, auto_arrange, grid; };

/* new files' places: where they were dropped or made, once they turn up */
struct DeskPending { char name[NAME_MAX + 1]; int x, y; };

extern Display *desk_dpy;
extern Window desk_root;
extern UiWindow *desk_win;
extern Widget *desk_canvas, *desk_edit;
extern Item desk_items[MAX_ITEMS];
extern int desk_nitems, desk_focus, desk_scr_w, desk_scr_h;
extern char desk_dir[PATH_MAX], desk_trash_files[PATH_MAX + 8];
extern int desk_ino, desk_trash_full;
extern Atom desk_a_rootpm, desk_a_workarea, desk_a_me;
extern Pixmap desk_rootpm;
extern int desk_wa_x, desk_wa_y, desk_wa_w, desk_wa_h;
extern struct DeskCfg desk_cfg;
extern Picture desk_tint;
extern Picture desk_ghost_alpha;
extern int desk_press_x, desk_press_y, desk_pressing, desk_moving, desk_banding, desk_band_x, desk_band_y, desk_ghost_dx, desk_ghost_dy, desk_ghosts;
extern int desk_drop_target;
extern Time desk_last_click;
extern int desk_last_click_item;
extern int desk_renaming;
extern char desk_rename_name[NAME_MAX + 1];
extern struct DeskPending desk_pending[64];
extern int desk_npending;
extern char desk_typed[64];
extern long desk_typed_at;
extern int desk_sort_key;
extern int desk_paste_x, desk_paste_y, desk_paste_links;
extern int desk_new_x, desk_new_y;
extern const XselHooks desk_hooks;

/* desktop_input.c */
int desk_canvas_event(Widget *wd, XEvent *e);
int desk_on_key(UiWindow *uw, KeySym sym, unsigned state);

/* desktop.c */
void desk_item_path(const Item *it, char *out, size_t n);
void desk_settings(void);
void desk_setting_set(const char *key, int v);
int desk_taken(int x, int y, int skip);
void desk_free_slot(int want_x, int want_y, int skip, int *x, int *y);
void desk_save_positions(void);
void desk_arrange(int by);
void desk_reload(void);
int desk_item_at(int x, int y);

/* desktop_draw.c */
void desk_read_rootpm(void);
void desk_draw_canvas(Widget *wd, Surface *s);
void desk_redraw(void);
void desk_exe_icons_arrived(void);
void desk_select_none(void);
int desk_nselected(void);
int desk_selected_paths(char ***out);
void desk_band_select(int add);

/* desktop_ops.c */
void desk_open_item(int i);
void desk_open_selected(void);
void desk_properties(int i);
void desk_delete_selected(int forever);
void desk_empty_trash(void);
void desk_cut_copy(int cut);
void desk_remember_place(char **paths, int n, int x, int y);
int desk_transfer(char **paths, int n, const char *dir, int move, int was_cut);
void desk_make_links(char **paths, int n, const char *dir);
void desk_paste(int links, int x, int y);
void desk_end_rename(int commit);
void desk_rename_enter(Widget *w);
void desk_rename_escape(Widget *w);
void desk_rename_blur(Widget *w);
void desk_rename_typed(Widget *w);
void desk_start_rename(int i);
int desk_can_rename(void);
void desk_rename_selected(int i);
void desk_renamed(const char *was, const char *is);
void desk_new_folder(void);
void desk_new_file(const char *tmpl);
void desk_new_shortcut(void);

#endif
