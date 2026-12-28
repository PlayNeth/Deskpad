/* What the files of the Explorer's own window (main.c, bars.c, tabs.c, menus.c...) share with each other;
 * explorer.h is the whole program's. */
#ifndef DESKPAD_EXPLORER_WINDOW_H
#define DESKPAD_EXPLORER_WINDOW_H

#include "explorer.h"
#include <limits.h>

#define MAX_HISTORY 64
#define MAX_SEL 65536   /* (what's looked at for the menus and the bars; what's done is done to all: selected_paths) */

enum { TB_BACK, TB_FWD, TB_UP, TB_SEP1, TB_CUT, TB_COPY, TB_PASTE, TB_DELETE, TB_SEP2, TB_VIEWS, NTB };

enum {
	M_NEWFOLDER = 1, M_UNDO, M_OPEN, M_DELETE, M_RENAME, M_PROPS, M_CLOSE, M_CUT, M_COPY, M_COPY_PATH, M_PASTE, M_SELALL, M_INVERT,
	M_V_ICONS, M_V_SMALL, M_V_LIST, M_V_DETAILS, M_V_THUMBS, M_S_NAME, M_S_SIZE, M_S_TYPE, M_S_DATE, M_HIDDEN, M_PANE, M_PREVIEW,
	M_REFRESH, M_FOLDERS, M_BACK, M_FWD, M_UP, M_HOME, M_TRASH, M_TERMINAL, M_MAP_DRIVE, M_ABOUT, M_DELETE_FOREVER, M_RESTORE, M_EMPTY, M_SEND_DESKTOP,
	M_NEWTEXT, M_OPTIONS, M_NEWTAB, M_CLOSETAB, M_TAB_CLOSE, M_REOPENTAB, M_OPENTAB, M_COMPUTER, M_UNMOUNT, M_EJECT, M_POWEROFF,
	M_EXTRACT_HERE, M_EXTRACT_TO, M_ARCHIVE, M_SCAN, M_WALLPAPER, M_SLIDESHOW,
	M_LOCATION, M_PIN, M_UNPIN, M_T_OPEN, M_T_TAB, M_T_WINDOW, M_T_PROPS, M_T_UNMOUNT, M_T_EJECT, M_T_POWEROFF, M_FORMAT, M_T_FORMAT,
	M_TEMPLATE = 100,   /* (M_TEMPLATE + i: the i-th template) */
	M_CHOOSE = 299, M_OPENWITH = 300   /* (Open With: M_OPENWITH + i, the i-th program offered) */
};

extern UiWindow *win;
extern Widget *menubar, *toolbar, *addr, *addr_label, *pane, *list, *status, *rename_edit, *tree, *tabbar, *sbox;
extern BFont *title_font;
extern char cwd[PATH_MAX];
extern Entry *ents;
extern int nents;
extern int in_trash;
extern int in_search, search_pending;
extern int in_quick;
extern Entry *sres;
extern int nsres, csres;
extern char search_hint[NAME_MAX + 64];
extern int in_computer;
extern char vol_obj[MAX_VOLUMES][256], vol_mount[MAX_VOLUMES][4096], vol_icon[MAX_VOLUMES][64];
extern unsigned long long vol_total[MAX_VOLUMES], vol_free[MAX_VOLUMES];
extern int vol_mounted[MAX_VOLUMES];
extern char cwd_vol[256], cwd_vol_mount[4096];
extern int view, show_hidden, sort_by, sort_desc, show_pane, show_tree;
extern char *back_hist[MAX_HISTORY], *fwd_hist[MAX_HISTORY];
extern int nback, nfwd;
extern int renaming;
extern char rename_path[PATH_MAX];
extern char status_left[256], status_right[128];
extern int ntabs;
extern int nav_quiet;
extern int cur;
extern int tab_lit;
extern const XselHooks xsel_hooks;
extern char pin_target[PATH_MAX];
extern UiMenuItem new_items[3 + MAX_TEMPLATES];
extern UiSheet *props;
extern int props_only;

/* main.c */
void path_of(int i, char *out, size_t n);
const char *entry_key(int i);
int pick_entry(const char *name);
const char *path_label(const char *path);
const char *folder_name(void);
int selected(int *out, int max);
int can_paste(void);
void close_window(void);
void close_done(int ok);
void save_prefs(void);
void layout(UiWindow *uw);
int shows_thumbs(int v);
void thumb_icons(void);
void select_names(char **names, int n);
void load(int keep_selection);
void set_title(void);
void set_address(const char *text);
void set_columns(int mode);
int navigate(const char *path, int remember);
void open_location(int i);
void go_up(void);
void go_back(void);
void go_forward(void);
void open_selected(void);
void restore_selected(void);
void empty_trash(void);
void tree_picked(const char *path);

/* tabs.c */
void tab_switch(int k);
void tab_open(const char *path, int show);
void tab_close(int k);
void tab_reopen(void);
int tab_can_reopen(void);
void tab_menu_close(void);   /* (Close Tab, in a tab's own menu: that one) */
int tab_folders(const char **out, int max);   /* (each tab's folder: how many; the shown one is cur) */
void tabs_again(char *const *folders, int n, int shown);
void draw_tabbar(Widget *wd, Surface *s);
int tabbar_event(Widget *wd, XEvent *e);
void tab_disks_changed(void);
int tab_drop_at(int x, int y, char *dir, size_t n);
void tree_middle(const char *path);
void list_middle(Widget *wd, int item);

/* restore.c: the windows' folders, for them to be opened again in the next session */
void folders_tell(void);
int restore_main(void);      /* `--restore`: a process for each window there's to be (1: this is one of them; 0: that's done) */
const char *restore_first(void);   /* (the folder it shows, as restore_main has it) */
void restore_place(void);    /* its other tabs, and the window where it was: before it's shown */
void restore_shown(void);    /* (and once it is: the next one's turn) */

/* find.c */
int search_list(Entry **out);
void search_hint_set(void);
void search_end(int reload);
void search_go(void);
void search_typed(Widget *wd);
void search_enter(Widget *wd);
void search_escape(Widget *wd);
void quick_show(void);

/* bars.c */
void update_status(void);
void draw_status(Widget *wd, Surface *s);
void draw_pane(Widget *wd, Surface *s);
int tb_enabled(int i);
void draw_toolbar(Widget *wd, Surface *s);
int toolbar_event(Widget *wd, XEvent *e);

/* preview.c: the Preview Pane */
extern int show_preview, preview_w;   /* (as set: on, and how wide) */
void preview_create(void);
int preview_layout(int x, int y, int w, int h);   /* (its place, out of the files': how much of w is left to them) */
void preview_follow(void);            /* (another file may be chosen, or the same one changed) */
void preview_toggle(void);

/* menus.c */
void menu_chosen(UiWindow *uw, int id);
void views_menu(int x_root, int y_root);
void menubar_clicked(Widget *wd);
void list_context(Widget *wd, int item, int x_root, int y_root);
void tree_context(const char *path, int kind, int x_root, int y_root);

/* volumes.c */
void disk_size_text(unsigned long long bytes, char *out, size_t n);
int list_volumes(Entry **out);
void disk_opened(int ok, const char *text, void *arg);
void disk_done(int ok, const char *text, void *arg);
const Volume *volume_of(int i);
const Imager *imager_of(int i);   /* (entry i of My Computer, when it's a scanner or a camera) */
void open_volume(int i);
void volume_action(int what);
void disks_changed(void);

/* ops.c */
void apply_dims(void);
void clip_lost(void);
int selected_paths(char ***out);
void do_cut_copy(int cut);
int transfer(char **paths, int n, const char *dir, int move, int was_cut);
void do_paste(void);
void do_delete(int forever);

/* views.c */
extern int default_view, default_sort, default_desc;
void views_recall(const char *dir);
void views_store(const char *dir);

void new_folder(void);
void new_file(const char *tmpl);
int new_menu(void);
void rename_enter(Widget *wd);
void rename_escape(Widget *wd);
void rename_blur(Widget *wd);
void rename_typed(Widget *wd);
void start_rename(int i);
void rename_selected(void);

/* dnd.c */
void draw_drag_overlay(UiWindow *uw, Surface *s);
void start_drag(Widget *wd, int x_root, int y_root);
int more_events(XEvent *e);

/* props.c */
off_t selection_size(const int *sel, int n, int *counting);
void show_properties(void);
/* a child process whose standard output is a pipe to here: 1 in it, 0 here (*fd -1: it couldn't be, errno why); and ended */
int piped_start(int *fd, pid_t *pid);
void piped_stop(int *fd, pid_t *pid);

/* checksums.c: a page of Properties */
void checksums_page(UiSheet *sheet, int page, const char *path);   /* (path: kept, and read when it's shown) */
void checksums_shown(void);                                        /* (another page is: this one?) */
void checksums_again(void);
void checksums_gone(void);

#endif
