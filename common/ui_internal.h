/* What the toolkit's own files (ui.c, ui_*.c) share with each other: nothing here is for the programs, whose
 * header is ui.h. */
#ifndef DESKPAD_UI_INTERNAL_H
#define DESKPAD_UI_INTERNAL_H

#include "ui.h"
#include "effects.h"

#define TAB_H 18          /* a tab's header */
#define CHECK 13          /* check box square */
#define THUMB_W 11        /* trackbar thumb */
#define ROW_H 16          /* drop-down and list rows */
#define SCROLL_W 16
#define MENU_MAX 40
#define HEAD_H 18          /* Details: the headings (none when it has no columns: one name a row, the whole width) */
#define LIST_HEAD_H(wd) ((wd)->head_h > 0 ? (wd)->head_h : HEAD_H)   /* (a list's own, when it asked for taller) */

/* the drop-down list of a combo box, while open */
struct UiDrop {
	Window win;
	Surface buf, phys;   /* (phys: right to left, buf flipped, as it's shown) */
	Widget *owner;
	int x, y, w, h, hover, rows;
	int scroll;       /* how far down it's scrolled, in pixels (as the lists are: the thumb moves it smoothly) */
	int held, grab, step, page, ptr;   /* (its scroll bar held: 1 the thumb dragged, 3 an arrow or the track repeating) */
	char chars[16];   /* (a key's characters, typed to find an item) */
	int typed;
};

/* a popup menu's window and what's in it (ui_menu.c) */
typedef struct {
	Window win;
	Surface buf;
	UiMenuItem items[MENU_MAX];
	char *labels[MENU_MAX];
	UiMenuItem *subs[MENU_MAX];   /* (the submenus, copied: the caller's may be gone by the time they open) */
	int n, x, y, w, h, hover;
	int acc_x;                    /* (where the shortcuts' column starts: a label's text after a tab, "Open...\tCtrl+O") */
	Fx fx;                        /* (its fade, or unrolling, and its shadow: Display Properties > Effects) */
	Surface phys;                 /* (right to left: buf flipped, as it goes to the screen) */
	short key_at[MENU_MAX];       /* (each item's access key: its byte + 1, 0 none) */
	int cues;                     /* (their lines shown: opened by a key, or Alt pressed in it) */
} Menu;

/* the popup menu that's open */
struct UiPmenu {
	Menu m[2];                 /* the menu, and the submenu open beside it (m[1].win: None when there's none) */
	int sub_of;                /* (the item of m[0] whose submenu is open; -1) */
	UiWindow *owner;
	Widget *bar;               /* the menu bar it dropped from, or NULL */
	void (*cb)(UiWindow *uw, int id);
	int held, from_x, from_y;  /* (opened with a button down, the pointer there and not gone on yet) */
};

/* where everything in a list goes, for the view it's in */
typedef struct {
	int ix, iy, iw, ih;    /* the inside (past the border, the headings, the scroll bars) */
	int cell_w, cell_h;
	int per_row;           /* grids: items in a row */
	int rows_vis;          /* rows that fit (List view: items in a column) */
	int total;             /* rows in all (List view: columns in all) */
	int cols_vis;          /* List view: whole columns that fit */
	int vbar, hbar;
	int content_w;         /* Details: its columns' width (past the list's: it scrolls sideways) */
} Lay;

/* (each is described where it's defined) */
extern Display *ui_dpy;
extern int ui_scr;
extern BFont *ui_plain, *ui_bold, *ui_menu_plain, *ui_menu_bold, *ui_icon_plain;
BFont *ui_bar_font(const Widget *wd);
extern UiWindow *ui_windows;
extern UiWindow *ui_last_focused;
extern struct UiDrop ui_drop;
extern int ui_checking;
extern int ui_rtl;   /* (the windows laid out right to left: ui.h's ui_right_to_left) */
void ui_present(UiWindow *uw, int x, int y, int w, int h);   /* (buf's part to the window: flipped, right to left) */
int *ui_event_x(XEvent *e);   /* (a pointer event's x, window-relative: NULL for other events) */
void ui_event_logical(XEvent *e);   /* (the screen's pixels to the program's; a mirrored window's x flipped) */
extern struct UiPmenu ui_pmenu;
extern unsigned ui_last_context_mods;

/* ui_draw.c */
void ui_arrow_up(Drawable d, int cx, int cy, RGB c);
int ui_tab_x(const Widget *wd, int i, int *w);
int ui_check_lines(Widget *wd);   /* (a check box or radio button given two lines' height wraps) */
int ui_menubar_at(const Widget *wd, int x, int *ix, int *iw);
void ui_redraw_rects(UiWindow *uw, XRectangle *r, int n);
void ui_refresh(UiWindow *uw);

/* ui_list.c */
int ui_h_total(const Widget *wd, const Lay *L);
int ui_big_view(const Widget *wd);
void ui_list_layout(const Widget *wd, Lay *L);
void ui_clamp_scroll(Widget *wd, const Lay *L);
void ui_draw_list(UiWindow *uw, Widget *wd, Surface *s);
int ui_item_rect(Widget *wd, int i, XRectangle *r);
void ui_band_to(Widget *wd, int x, int y);
void ui_list_press(UiWindow *uw, Widget *wd, XButtonEvent *e);

/* ui.c */
int ui_visible(const Widget *wd);
int ui_focusable(const Widget *wd);
void ui_check_window(UiWindow *uw);

/* ui_drop.c */
void ui_drop_draw(void);
void ui_drop_close(void);
void ui_drop_open(Widget *wd);
void ui_hold_yield(const UiWindow *to);   /* (another window's shown: the one that has the pointer and the keys goes) */
void ui_choose_item(Widget *wd, int i);
int ui_type_ahead(Widget *wd, const char *chars, int n, Time t, int from);
int ui_type_find(const void *who, int count, const char *(*text)(const void *who, int i), const char *chars, int n, Time t, int from);
void ui_drop_event(XEvent *e);

/* ui_edit.c */
void ui_caret_focus(UiWindow *uw, int in);   /* (the keyboard came to a window, or left it) */
void ui_draw_edit(UiWindow *uw, Widget *wd, Surface *s);
void ui_edit_unselect(Widget *wd);
int ui_word_char(unsigned char c);
void ui_edit_move(Widget *wd, int to, int shift);
void ui_edit_key(Widget *wd, KeySym sym, const char *chars, int n, int ctrl, int shift);
int ui_edit_byte_at(const Widget *wd, int x, int y);

/* ui_keys.c */
extern int ui_keys_hide, ui_keys_by_key, ui_keys_alt;
void ui_keys_alt_event(XKeyEvent *e);
void ui_keys_unshow(UiWindow *uw);
void ui_keys_focused(UiWindow *uw);
void ui_keys_init(void);
int ui_keys_shown(const UiWindow *uw);
void ui_keys_update(UiWindow *uw);
void ui_keys_assign(const char *const *texts, const int *lens, int n, short *at);
unsigned ui_keys_char(const char *t, int at);
#define UI_KEYS_CHARS 5
int ui_keys_event_chars(XKeyEvent *e, const char *chars, int n, unsigned out[UI_KEYS_CHARS]);
Widget *ui_keys_find(UiWindow *uw, const unsigned *want, int nw, int *item);
Widget *ui_keys_label_control(UiWindow *uw, Widget *lab);

/* ui_menu.c */
void ui_pmenu_fx_flush(void *arg);
void ui_pmenu_draw(Window w);
void ui_pmenu_close(void);
void ui_pmenu_event(XEvent *e);

/* ui_scroll.c */
void ui_thumb(int track, int first, int vis, int total, int *pos, int *len);
void ui_list_bar_repeat(void *arg);
void ui_list_bar_press(UiWindow *uw, Widget *wd, const Lay *L, int axis, int rel);
void ui_list_bar_motion(Widget *wd, int x, int y);
void ui_list_bar_release(Widget *wd);

/* ui_input.c */
KeySym ui_key_sym(XKeyEvent *e);
int ui_key_chars(XKeyEvent *e, char *out, KeySym *sym);
void ui_key_event(UiWindow *uw, XKeyEvent *e);
void ui_button_press(UiWindow *uw, XButtonEvent *e);
void ui_pointer_motion(UiWindow *uw, XMotionEvent *e);
void ui_pointer_left(UiWindow *uw);
void ui_button_release(UiWindow *uw, XButtonEvent *e);

#endif
