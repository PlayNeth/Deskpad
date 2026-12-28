/* What the taskbar's own files (taskbar.c, taskbar_*.c) share with each other; deskpad.h has what the rest of
 * Deskpad calls. */
#ifndef DESKPAD_TASKBAR_INTERNAL_H
#define DESKPAD_TASKBAR_INTERNAL_H

#include "deskpad.h"

#define START_W tb_start_width()
#define TASK_H 22
#define TOP_PAD 4                /* the taskbar's raised top edge plus the gap above its buttons */
#define QL_W 23                  /* a Quick Launch button */
#define MAX_PINNED 32
#define HIDE_DELAY 450           /* ms from the pointer's leaving it to its hiding, when it's to */
#define DESK_W 10                /* the show desktop button, at the far right (as in Windows 7 and later) */
/* ---- the modern taskbar: a button per program, pinned ones first; flat until running ---- */

#define GROUP_W 32
#define MAX_GROUPS 64
#define GROUP_WINS 32

typedef struct {
	Window w;
	Surface buf;
	int mon, x, y, bw, bh;
	Client *t[64];
	int tx[64], tw[64], nt;
} SubBar;

struct TaskButton { Client *c; int x, y, w, h, cut; };

typedef struct {
	const char *key;             /* the app id, or "class:..." (the first window's; valid until the next draw) */
	const char *id;              /* its desktop file id, or NULL */
	int pinned, x, nwin;
	Client *win[GROUP_WINS];     /* oldest first */
} Group;

extern Window tb_bar;
extern Surface tb_buf;
extern int tb_start_down;
extern int tb_hidden;
extern long tb_hide_due;
extern char tb_shown_clock[40];
extern int tb_clock_x0, tb_clock_x1, tb_clock_y0, tb_area_right;
extern int tb_pager_x0, tb_pager_x1, tb_pager_y0, tb_pager_y1;
extern SubBar tb_sub_bars[8];
extern int tb_nsub_bars;
extern struct TaskButton tb_tasks[256];
extern int tb_ntasks;
extern Client *tb_pressed_task;
extern char *tb_pinned[MAX_PINNED];
extern int tb_npinned, tb_ql_x;
extern int tb_ql_hover, tb_ql_pressed;
extern Client *tb_hidden_by_desk[256];
extern int tb_nhidden, tb_desk_pressed, tb_desk_hover;
extern Window tb_tip;
extern int tb_pin_press_x, tb_pin_dragging;
extern Group tb_groups[MAX_GROUPS];
extern int tb_ngroups, tb_g_hover, tb_g_pressed, tb_g_button;

/* taskbar_draw.c */
void tb_clock_text(char *out, size_t n);
void tb_clock_changed(const char *now);   /* (it shows something else: no more drawn than that takes) */
void tb_task_icon(Client *c, int x, int y);

/* taskbar.c */
int tb_start_width(void);
int tb_is_vertical(void);
void tb_bar_rect(int *x, int *y, int *w, int *h);
void tb_bar_place(void);
int tb_popup_y(void);
void tb_open_run(const MenuItem *it);
void tb_start_closed(void);
void tb_tip_hide(void);
void tb_tip_want(const void *owner, const char *text, int x);
void tb_clock_tip_want(int x);

/* taskbar_groups.c */
void tb_ql_load(void);
void tb_ql_save(void);
int tb_ql_visible(int *idx);
void tb_pin_move(int a, int b);
int tb_pin_slot(int x, int first_x, int w);
void tb_build_groups(void);
int tb_group_at(int x, int y);
const char *tb_group_name(const Group *g);
void tb_group_launch(const Group *g);
int tb_group_active(const Group *g);
int tb_ql_at(int x, int y);
int tb_desk_at(int x, int y);

/* taskbar_menus.c */
void tb_app_context(const char *id, const char *command, int x, int y);
void tb_window_list(const Group *g, int x);
Client *tb_group_last_used(const Group *g);
void tb_group_context(const Group *g, int x);
void tb_draw_groups(Pixmap pm, int x, int limit, int by);
void tb_menu_context(const MenuItem *it, int x, int y);
void tb_bar_menu(int x, int y);
int tb_start_search(const char *query, const MenuItem **out);

#endif
