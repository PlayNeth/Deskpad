/* What the file dialog's own files (browse.c, browse_*.c) share with each other; browse.h is the programs'. */
#ifndef DESKPAD_BROWSE_INTERNAL_H
#define DESKPAD_BROWSE_INTERNAL_H

#include "browse.h"
#include "ui.h"
#include <sys/types.h>
#include <time.h>

#define COMPUTER_DIR "::computer"
#define MAX_HIST 64
#define MAX_EXTS 32
/* filename autocomplete popup (Save As / Open) */
#define AC_MAX 8
#define MAX_RESULTS 500   /* (a search's, at most) */

typedef struct {
	char *name;
	char *path;       /* full path (set in My Computer view; NULL in normal dirs) */
	char *dev;        /* (My Computer: a disk that isn't mounted, its device, "/dev/sdb1": opened, it's mounted) */
	int dir;
	int hidden;
	off_t size;
	time_t mtime;
	const char *icon;
	char type_desc[64];
} BrowseEntry;


enum {
	BM_OPEN = 1,
	BM_NEWFOLDER,
	BM_RENAME,
	BM_DELETE,
	BM_REFRESH,
	BM_HIDDEN,
	BM_VIEW_ICONS,
	BM_VIEW_SMALL,
	BM_VIEW_LIST,
	BM_VIEW_DETAILS,
	BM_SORT_NAME,
	BM_SORT_SIZE,
	BM_SORT_TYPE,
	BM_SORT_DATE,
};

/* the toolbar band (Explorer's): Back, Forward, Up | New folder | Views */
enum { TB_BACK, TB_FWD, TB_UP, TB_SEP1, TB_NEWDIR, TB_SEP2, TB_VIEW, TB_COUNT };

extern UiWindow *b_win;
extern Widget *b_in_lbl, *b_path, *b_toolbar, *b_tree, *b_list, *b_search, *b_sbar, *b_enc_lbl, *b_enc;
extern int b_searching, b_search_all;   /* (the list shows a search's results: in b_dir's folders, or everywhere) */
extern char b_search_q[256];
extern Widget *b_name_lbl, *b_name, *b_type_lbl, *b_type, *b_ok, *b_cancel, *b_rename, *b_ac;
extern char b_dir[1024];
extern BrowseEntry *b_ents;
extern int b_n;
extern int b_save, b_folder;
extern int b_view;
extern int b_hidden;
extern int b_sort_col, b_sort_desc;
extern const char *b_open_exts[MAX_EXTS + 1];
extern int b_has_open_exts;
extern int b_open_all;
extern char b_glob[128];
extern char b_save_exts[16][16];
extern const char *b_filter[2];
extern const char *const *b_exts;
extern const char *b_default_icon;
extern void (*b_picked)(const char *path);
extern void (*b_saved)(const char *path, int type);
extern char b_hist[MAX_HIST][1024];
extern int b_hist_n, b_hist_pos;
extern int b_tb_hover, b_tb_press;
extern int b_rename_idx;
extern char b_del_path[2048];
extern char b_replace_path[2048];
extern int b_ac_idx[AC_MAX];
extern int b_ac_n;
extern int b_ac_sel;
extern int b_ac_suppress;

/* browse.c */
void b_prefs_save(void);
void b_entries_free(void);

/* browse_list.c */
void b_mount_stop(void);
void b_mount_start(const char *dev);
void b_entry_full_path(int i, char *out, size_t n);
void b_ac_hide(void);
void b_ac_set_name(const char *s);
void b_name_changed(Widget *w);
void b_name_blur(Widget *w);
void b_draw_ac(Widget *w, Surface *s);
int b_ac_event(Widget *w, XEvent *e);
void b_browse_fill(const char *select_name);
void b_navigate_to(const char *dir, int record);
int b_is_real_fs(const char *fstype, const char *mnt);
void b_unescape_mount(const char *in, char *out, size_t n);
void b_search_typed(Widget *w);
void b_search_enter(Widget *w);
void b_search_escape(Widget *w);
void b_search_end(void);
void b_draw_sbar(Widget *w, Surface *s);
void b_set_columns(int search);   /* (Details: a folder's, or a search's with its Folder) */
int b_sbar_event(Widget *w, XEvent *e);
void b_go_back(void);
void b_go_forward(void);
void b_go_up(void);

/* browse_bars.c */
void b_describe_file(const char *name, int is_dir, mode_t mode, const char **icon, char *desc, size_t dn);
void b_fmt_size(off_t sz, char *out, size_t n);
void b_fmt_date(time_t t, char *out, size_t n);
int b_cmp_entry(const void *pa, const void *pb);
void b_expand_tilde(const char *in, char *out, size_t n);
void b_norm_path(char *p);
void b_remember_dir(const char *file);   /* (a file was picked or saved: the program's dialogs open in its folder next time) */
int b_tb_width(void);
void b_draw_toolbar(Widget *wd, Surface *s);
int b_tb_event(Widget *wd, XEvent *e);

/* browse_tree.c */
Widget *b_tree_create(UiWindow *uw);
void b_tree_show(const char *dir);
void b_tree_free(void);

/* browse_ops.c */
void b_end_rename(int commit);
void b_rename_enter(Widget *w);
void b_rename_escape(Widget *w);
void b_rename_blur(Widget *w);
void b_create_new_folder(void);
void b_open_item(Widget *w);
void b_item_chosen(Widget *w);
void b_save_clicked(Widget *w);
void b_ok_clicked(Widget *w);
void b_type_changed(Widget *w);
void b_path_entered(Widget *w);
void b_cancel_clicked(Widget *w);
void b_header_clicked(Widget *w, int col);
void b_menu_chosen(UiWindow *uw, int id);
void b_list_context(Widget *wd, int item, int x_root, int y_root);
int b_on_key(UiWindow *uw, KeySym sym, unsigned state);

#endif
