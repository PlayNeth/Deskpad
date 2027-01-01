/* A small Windows 2000-style widget toolkit on Deskpad's drawing code: dialogs and property sheets
 * for the Control Panel, list views for it and the file explorer. Windows are ordinary top-levels
 * (Deskpad frames them); widgets are drawn into one buffer per window. */
#ifndef DESKPAD_UI_H
#define DESKPAD_UI_H

#include "draw.h"
#include "font.h"
#include "icons.h"

typedef enum {
	UI_LABEL,      /* text; `value` 1: bold */
	UI_BUTTON,     /* push button; on_change on click */
	UI_CHECK,      /* check box; value 0/1 */
	UI_RADIO,      /* radio button; value 0/1, one per `group` */
	UI_GROUP,      /* group box frame with a title */
	UI_TABS,       /* tab strip and page frame; value: the page shown; items: the labels */
	UI_TRACKBAR,   /* slider: value from min to max, snapping to each `step` (a tick mark at each); `view` 1:
	                  upright, the top being max (as Windows' volume sliders) */
	UI_COMBO,      /* drop-down list; value: the item chosen (-1: none); items */
	UI_EDIT,       /* one line of text: `text` */
	UI_LIST,       /* list view: items, item_icons; value: selected (-1: none); view: UI_VIEW_* */
	UI_ICON,       /* a picture: icon_name (or draw callback) */
	UI_CUSTOM,     /* drawn by `draw`, events to `event` */
	UI_MENUBAR,    /* File Edit View...: items; on_change with `value` = the one clicked (open it with ui_menu) */
	UI_PROGRESS,   /* progress bar: value of max; max 0: not known, blocks going round (value: how far round) */
} UiType;

/* list views. Items are "name\tcolumn 2\tcolumn 3..." (only the name outside Details) */
enum {
	UI_VIEW_ICONS,     /* large icons, rows of them */
	UI_VIEW_SMALL,     /* small icons, rows of them */
	UI_VIEW_LIST,      /* small icons in columns, scrolling sideways */
	UI_VIEW_DETAILS,   /* one a row, with columns and their headers */
	UI_VIEW_THUMBS,    /* pictures 96 pixels big in frames, rows of them: an item icon named "#thumb/..." is drawn
	                      whole (registered at 96), any other at 48 in the frame's middle */
	UI_VIEW_PLAIN,     /* a list box: one name a row, no icons, no headings */
};

typedef struct UiWindow UiWindow;
typedef struct Widget Widget;
typedef void (*UiCallback)(Widget *w);

struct Widget {
	UiType type;
	UiWindow *win;
	int x, y, w, h;
	char text[512];
	int disabled, hidden, hide_tabs;
	Widget *tabs;              /* shown only while this tab control shows `page` (NULL: always) */
	int page;
	int value, min, max, step, group;
	int is_default, is_cancel; /* push buttons: Enter, Escape */
	char **items;              /* combo, tabs, list */
	char **item_icons;         /* list: icon names (NULL entries: a stand-in) */
	int nitems;
	int view, scroll;          /* list: how far it's scrolled down, in pixels (edits: sideways) */
	int caret, all_selected;   /* edit (all_selected: the whole text selected) */
	int sel_on, sel_at;        /* edit: part of it selected, from sel_at to the caret (Shift and the arrows, a drag) */
	int password;              /* edit: shown as stars, and never copied */
	const char *hint;          /* edit: shown grayed while it's empty and not being typed in ("Search Documents") */
	int lead;                  /* edit: room kept before the text (icon_name drawn there, 16 pixels: a search box's
	                              magnifier) */
	int wrap;                  /* edit: the text wraps at the box's width, each line centred (icon names renamed
	                              in place); ui_edit_fit gives the box the text needs */
	int read_only;             /* edit: selected and copied from, not typed in (gray, as Windows' were; one that wraps
	                              is a sunken box, its lines from the left) */
	char icon_name[128];
	int icon_size;
	UiCallback on_change;      /* clicked, toggled, moved, chosen, edited; list: the selection changed */
	UiCallback on_activate;    /* list: double-click or Enter; edit: Enter */
	UiCallback on_escape;      /* edit: Escape (instead of closing the window) */
	UiCallback on_blur;        /* the focus went elsewhere */
	/* lists */
	char *sel, *sel_prev;      /* which items are selected (multi), and as last drawn (the toolkit's) */
	int multi, anchor;         /* multi: Ctrl/Shift select several; anchor: where Shift ranges start */
	int full_row;              /* Details: a click anywhere on a row picks it (not only on its name) */
	int hscroll;               /* List view: how far it's scrolled sideways, in pixels */
	char *cols[8];             /* Details: the column headings */
	int col_w[8], col_right[8], ncols;
	int sort_col, sort_desc;   /* (drawn as a little arrow in that heading) */
	int resizing, resize_x;    /* (a heading's edge being dragged: its column + 1) */
	int cell_w_cache;          /* (List view: the column width the names need; 0 = work it out again) */
	char *dim;                 /* list: items drawn ghosted (cut, waiting to be pasted) */
	const char *tint;          /* list, small-icon views: rows tinted pale yellow where tint[i] (the owner's, nitems
	                              long: a file dialog's names that match what's typed) */
	unsigned dim_gen;          /* (bumped by ui_list_dim: redraws) */
	int band, band_x0, band_y0, band_x1, band_y1;   /* (a selection rectangle being dragged, in the content's
	                                                   coordinates: unscrolled) */
	char *band_base;           /* (what was selected before it, for Ctrl+drag) */
	int drag_armed, drag_x, drag_y, pending_single;   /* (pressed on an item: a drag, or on release, select it alone) */
	int highlight;             /* list: an item shown as a drop target (-1: none) */
	int editing;               /* list, Icons and Thumbnails: an item whose name isn't drawn, a box over it being
	                              typed in instead (-1: none) */
	int sb_drag, sb_axis, sb_grab, sb_step, sb_ptr, sb_page;   /* (a list's scroll bar held: 1/2 its thumb dragged,
	                                                              3 an arrow or the track repeating) */
	void (*on_drag)(Widget *wd, int x_root, int y_root);   /* list: items dragged (past a few pixels) */
	void (*on_header)(Widget *wd, int col);
	void (*on_context)(Widget *wd, int item, int x_root, int y_root);   /* right-click (item -1: empty space) */
	void (*on_middle)(Widget *wd, int item);   /* list: a middle-click (item -1: empty space) */
	/* list, small-icon views and list boxes: a check box before each item, ticked where checks[i] (the owner's, nitems long);
	   a click on one, or Space, calls on_check, which changes it */
	const char *checks;
	void (*on_check)(Widget *wd, int item);
	/* list, small-icon views: a tree. levels[i]: how far in item i is; expand[i]: 1 a closed box before it (+),
	   2 an open one (-), 0 none (the owner's, nitems long). A click on a box, or Left and Right in Details, calls
	   on_expand, which opens or closes it (and changes the items) */
	const char *levels, *expand;
	void (*on_expand)(Widget *wd, int item);
	/* list, Details: a column's cell drawn by the owner (1: it did; 0: the text as usual) within w x h */
	int (*draw_cell)(Widget *wd, Surface *s, int item, int col, int x, int y, int w, int h);
	/* list, Details: the headings' height (0: one line), and a heading drawn by the owner on its raised button
	   (1: it did, sort arrow and all; 0: the name as usual) */
	int head_h;
	const char *heads;         /* list, Details: items that head a group (bold, no picture, no columns: the owner's,
	                              nitems long) */
	int row_select;            /* list, Details: the whole row highlighted when chosen (Task Manager's, as Windows had
	                              it), not only the name */
	int (*draw_head)(Widget *wd, Surface *s, int col, int x, int y, int w, int h);
	void (*draw)(Widget *w, Surface *s);          /* UI_CUSTOM, UI_ICON (optional) */
	int (*event)(Widget *w, XEvent *e);           /* UI_CUSTOM: 1 when handled (presses of buttons 1-5; the
	                                                 motion and release only after button 1's) */
	/* UI_CUSTOM: typed in when it has the focus (it takes the focus then): each key, with the text it makes (UTF-8,
	   n bytes; dead keys composed); 1 when used */
	int (*on_text)(Widget *w, KeySym sym, const char *chars, int n, unsigned state);
	int right_drag, mid_drag;  /* UI_CUSTOM: the right or the middle button's motion and release heard too (Paint's) */
	int has_caret;             /* UI_CUSTOM: drawn with a caret where it's typed in (ui_caret_shown): redrawn as it
	                              blinks, and as the window gains and loses the keyboard */
	int caret_box[4];          /* (where it is, as it was drawn last: ui_caret_is) */
	int keep_ltr;              /* (a document, a canvas, a timeline, a picture: its content left to right in a
	                              window laid out right to left, though the window's other parts are mirrored) */
	void *data;
	void (*on_free)(struct Widget *wd);   /* (its window's closed and it goes: so may its data) */
	unsigned sig;              /* (the toolkit's: its look at the last draw, to redraw only what changed) */
	int sig_value;
	unsigned short wrap_len[48];
	short wrap_n, wrap_w;   /* (labels: line breaks worked out for this text and width) */
	int clip;                  /* label: cut to its height, "..." where it's cut (else the text runs on below) */
	int flat;                  /* list: no sunken edge of its own (it sits in a frame its owner draws) */
	char wrap_ok;
	/* (access keys, the toolkit's (ui_keys.c): the character underlined, as its byte in the text + 1 (0: none); a
	   tab strip's and a menu bar's, one for each item; and the letter each had last, to give it the same again) */
	short key_at, item_key_at[24];
	unsigned key_was, item_key_was[24];
	Widget *next;
};

struct UiWindow {
	Window xwin;
	char *title;
	XIC ic;
	int spot[2];            /* (the caret's foot, as the input method was told last, for its list; the screen's pixels) */
	XIC ic_plain, key_ic;   /* (a password's, without the input method's server; the one keys go through now) */
	Surface buf;
	int w, h;
	int held;     /* (ui_hold's: the pointer and the keys are its own) */
	int dialog;   /* (made as a dialog: Escape with no Cancel button closes it; a program's own window it doesn't) */
	Widget *first, *last;
	Widget *focus, *pressed;
	int focused;                      /* (the keyboard's this window's now) */
	int pressed_inside, dragging;
	Time last_click;
	int last_item;
	void (*on_close)(UiWindow *uw);   /* the window manager's close button (default: ui_close) */
	void (*on_resize)(UiWindow *uw);  /* after w/h changed (resizable windows) */
	void (*on_destroy)(UiWindow *uw); /* about to be freed (forget any pointer to it) */
	void (*on_overlay)(UiWindow *uw, Surface *s);   /* drawn over the widgets, right before blitting */
	int (*on_key)(UiWindow *uw, KeySym sym, unsigned state);   /* first look at every key: 1 = used */
	Widget *hover;                    /* (the custom widget under the pointer, told of motion) */
	void *data;
	struct UiSheet *sheet;
	char icon[64];                    /* (ui_window_icon_named's: taken again when the icon theme changes) */
	int is_main;                      /* (ui_main_window: closed, the program ends) */
	Picture xpic;                     /* (the window's own picture: right to left, what buf's flipped into) */
	/* letters this window's own on_key takes with Alt (Explorer's Alt+D for its address bar): no access key is given
	   them, so what's underlined is what the key does */
	const char *alt_keys;
	int cues;                         /* (access keys' underlines shown: Alt held, and no click since) */
	unsigned keys_sig;                /* (what the access keys were worked out for) */
	long ground;                      /* (ui_window_ground's) */
	int shown, whole;                 /* (shown once; its picture its background till it's been put on the screen) */
	unsigned keys_quick;              /* (and the widgets as they stood then: unchanged, nothing's looked at again) */
	UiWindow *next;
};

int ui_init(void);   /* 0 on success: opens the display, fonts, input method */
void ui_set_class(const char *name);   /* WM_CLASS for the windows made after (default deskpad-control) */
const char *ui_class(void);
Display *ui_display(void);
/* what the X server fills a window with where something over it has gone, till the program draws there again: a color's pixel (the
   face of the windows, unless this says otherwise), or -1 for nothing, so what was there is seen till then */
void ui_window_ground(UiWindow *uw, long pixel);
/* on: something of the program's own is about to go from over its windows (a menu, a list): nothing's filled there, or it'd be
   seen as a blink of gray. Off: it's gone */
void ui_uncovering(int on);
/* the screen's size now (DisplayWidth/Height keep the size it had when the program started: after xrandr
   changes it, menus and popups would stop at the old edge) */
void ui_screen_size(int *w, int *h);
void ui_monitor_size(int *w, int *h);   /* (the monitor's that the pointer's on, where a new window goes) */
BFont *ui_font(int bold);
BFont *ui_icon_font(void);       /* (the names under icons: Appearance > Advanced's Icon) */
/* whether a widget's caret is to be drawn now: it has the focus, its window the keyboard, and it isn't in the dark half
   of its blink. Restarted (shown, and blinking from now) at each key and wherever it moves */
int ui_caret_shown(const Widget *wd);
/* (from its draw, always: where its caret is, shown or not, so that's all that's drawn as it blinks; not called: it has none now) */
void ui_caret_is(Widget *wd, int x, int y, int w, int h);
int ui_caret_foot(const UiWindow *uw, int *x, int *y);   /* the foot of what has the focus's, in the window's own pixels; 0: it has none */
void ui_caret_restart(void);
/* how wide text is in the toolkit's font (bold: its bold one): for sizing labels, buttons and boxes to their words
   (a button: + 16 for its edges; a check box or radio button: + 19 for its box) */
int ui_text_w(const char *text, int bold);
int ui_fit_w(const char *text, int more, int least);   /* (its words' width and so much more, but no less than that) */
int ui_text_lines(const char *text, int w, int bold);   /* (as a label that wide wraps it) */
int ui_label_h(const char *text, int w);   /* (a label that wide: 16 for a line, 30 for two...) */
int ui_check_h(const char *text, int w);   /* (a check box that wide: 18, or as tall as its wrapped lines need) */

/* a top-level window: a dialog (fixed size, close button only) or a resizable window */
UiWindow *ui_window(const char *title, int w, int h, int dialog);
void ui_set_title(UiWindow *uw, const char *title);   /* (nothing sent when it has it already) */
int ui_window_alive(UiWindow *uw);   /* (not closed since) */
Widget *ui_add(UiWindow *uw, UiType type, int x, int y, int w, int h, const char *text);
Widget *ui_groove(UiWindow *uw, int x, int y, int w);   /* (a line across, between what's above it and what's below) */
void ui_place(Widget *wd, int x, int y, int w, int h);   /* put somewhere else, and that big */
void ui_set_items(Widget *wd, const char *const *items, int n);   /* copies them */
/* a list's items again, left where it was scrolled to (they're read again while it's looked at) */
void ui_list_refill(Widget *list, const char *const *items, int n);
void ui_set_item_icons(Widget *wd, const char *const *icons, int n);
void ui_list_set_icon(Widget *wd, int i, const char *icon);   /* one item's icon name changed (redrawn) */
void ui_set_text(Widget *wd, const char *text);
/* an edit's text from byte from to byte to selected, the caret at to (a file's name without its extension, say) */
void ui_edit_select(Widget *wd, int from, int to);
Widget *ui_on_page(Widget *wd, Widget *tabs, int page);   /* belongs to that tab page (wd, given back) */
void ui_show(UiWindow *uw);
/* the whole screen for it, or its own place again: asked of the window manager (before ui_show: full screen from its
   first moment) */
void ui_fullscreen(UiWindow *uw, int on);
void ui_to_front(UiWindow *uw);   /* over the others, and the active one (minimized: put back) */
/* e says the keyboard has gone from w to another window: one that goes away then, as a menu would, goes now. (Not when it's the
   pointer that was over it, where the keyboard had been following the pointer; nor for a shortcut's grab) */
int ui_left(Window w, const XEvent *e);
void ui_show_by_pointer(UiWindow *uw);   /* (a dialog, by the pointer and all of it on the monitor that's on, in front) */
/* a window that pops up holds the pointer and the keys while it's there (its drop-down lists borrow the pointer, and give
   it back); let go before it's closed */
void ui_hold(UiWindow *uw, int on);
int ui_dropped(void);   /* (a drop-down list's open: a click beside it closes that alone) */
void ui_redraw(UiWindow *uw);
/* drawing straight in a window goes between a call that begins it (1) and, when that says so, one that ends it (0): a menu of the
   program's own that's open keeps its shadow throughout */
int ui_menus_over(int begin);
/* a window drawn into outside the toolkit (a video: w x h of src at (sx, sy), put at (x, y) in it): an open menu's
   shadow over it made again, so it doesn't keep showing what was there before */
void ui_drawn_under_menus(UiWindow *uw, Drawable src, int sx, int sy, int w, int h, int x, int y);
void ui_damage(Widget *wd);          /* redraw one widget now (for custom ones whose content changed) */
void ui_damage_rect(UiWindow *uw, int x, int y, int w, int h);   /* redraw an area now (what a widget left) */
/* a wrapping edit: the size its text needs, no wider than max_w (and no narrower than min_w) */
void ui_edit_fit(const Widget *wd, int min_w, int max_w, int *w, int *h);
void ui_list_show(Widget *wd, int i);   /* scroll a list so item i is in view */
int ui_list_selected(Widget *wd, int *out, int max);   /* the selected items, in order; how many */
void ui_list_select(Widget *wd, int i, int on);        /* (multi lists; single ones: value) */
void ui_list_select_all(Widget *wd, int on);
void ui_list_columns(Widget *wd, const char *const *names, const int *widths, const int *right, int n);
int ui_list_item_rect(Widget *wd, int i, int *x, int *y, int *w, int *h);   /* its label; 0 when out of view */

/* popup menus: at a root position, or below a menu bar's item; cb gets the chosen id. An item with `sub`
   opens that menu beside it (one level deep: a submenu's own `sub` is ignored). */
typedef struct UiMenuItem {
	const char *label;
	int id, disabled, checked, radio, separator, bold;
	const struct UiMenuItem *sub;
	int nsub;
} UiMenuItem;
void ui_menu(UiWindow *uw, const UiMenuItem *items, int n, int x_root, int y_root, void (*cb)(UiWindow *uw, int id));
void ui_menubar_open(Widget *bar, const UiMenuItem *items, int n, void (*cb)(UiWindow *uw, int id));
/* how tall such a menu is (one to open above a button at the screen's foot: at its top less this) */
int ui_menu_height(const UiMenuItem *items, int n);

/* a question: Yes / No (the first default); cb(1) for yes */
void ui_confirm(const char *title, const char *text, const char *icon, const char *yes, const char *no,
                void (*cb)(int yes, void *arg), void *arg);
/* changes not saved: Save (the first), Don't Save, Cancel, over owner; cb(1), cb(0), and cb(-1) for Cancel, Escape and the
   box closed. One at a time: 0 when it was there already (it comes to the top, and this cb isn't called) */
int ui_ask_save(UiWindow *owner, const char *title, const char *text, void (*cb)(int answer, void *arg), void *arg);
int ui_asking_save(void);   /* (1: it's there, waiting for its answer; it comes to the top) */

/* a file descriptor to watch (inotify, a pipe): cb when it's readable */
int ui_watch(int fd, void (*cb)(void *arg), void *arg);   /* (-1: no room for another: up to 32 at once) */
void ui_unwatch(int fd);
/* the waiting for those, X and the timers done by fn instead of poll() (same arguments and answer): a library with
   a loop of its own (GLib's) waits on its descriptors too, and runs what's due on them, before it returns */
struct pollfd;
void ui_poll_hook(int (*fn)(struct pollfd *fds, int n, int timeout_ms));
void ui_root_pos(Widget *wd, int *x, int *y);   /* a widget's top-left on the screen (right to left: its top-right) */
void ui_root_off(Widget *wd, int dx, int dy, int *rx, int *ry);   /* (a point dx, dy from a widget's corner) */
void ui_root_point(UiWindow *uw, int x, int y, int *rx, int *ry);   /* (a point in a window, on the screen) */
/* the windows laid out right to left (Arabic, Hebrew, Persian, Urdu; DESKPAD_RTL=1 or 0 says so for any): a
   window's whole drawing flipped on its way to the screen, its text and pictures the right way round, its pointer
   flipped coming in, as Windows mirrors its windows for those languages */
int ui_right_to_left(void);
int ui_logical_x(Window xwin, int x);   /* (a point across one of our windows, in its own terms: mirrored ones' from the right) */
int ui_language_rtl(void);   /* (the same rule, before ui_init or without it: the window manager's) */
void ui_close(UiWindow *uw);
void ui_close_clicked(Widget *wd);   /* (a Cancel or a Close button's on_change: its window closed) */
void ui_run(void);       /* until the last window closes, or ui_quit */
void ui_quit(void);
/* the program's main window: when it's closed the program ends, whatever other windows it has open (a Properties
 * window, a message). Without this they'd keep ui_run going, and a timer or a watched file would go on to
 * redraw the main window's widgets, which are gone */
void ui_main_window(UiWindow *uw);

/* property sheets: tabs, then OK / Cancel / Apply along the bottom (Windows' sizes and places).
 * Pages are laid out inside ui_sheet_page_rect. Apply starts disabled: ui_sheet_changed enables it.
 * on_apply runs for Apply and for OK (then the sheet closes). */
typedef struct UiSheet {
	UiWindow *win;
	Widget *tabs, *ok, *cancel, *apply;
	void (*on_apply)(UiWindow *uw);
} UiSheet;
UiSheet *ui_sheet(const char *title, const char *const *tabs, int ntabs, int w, int h,
                  void (*on_apply)(UiWindow *uw));
void ui_sheet_page_rect(const UiSheet *s, int *x, int *y, int *w, int *h);
void ui_sheet_changed(UiSheet *s);

/* a modal-looking message box (OK only); returns at once, the box closes itself */
void ui_message(const char *title, const char *text);
void ui_message_silent(const char *title, const char *text);   /* (when something else sounds for it) */

void ui_set_size_hints(UiWindow *uw, XSizeHints *h);   /* (XSetWMNormalHints, its sizes logical; x, y the screen's) */
void ui_window_icon_named(UiWindow *uw, const char *name);   /* (its icon in the title bar and the taskbar: the icon theme's) */

/* a one-shot timer (and cancelling one by its callback and argument) */
void ui_timer(int ms, void (*fn)(void *arg), void *arg);
void ui_timer_cancel(void (*fn)(void *arg), void *arg);

/* lists: ghost an item (on: 1) or not; the area under (x, y) in the window: its item, or -1 */
void ui_list_dim(Widget *wd, int i, int on);
int ui_list_item_at(Widget *wd, int x, int y);
/* clipboard text copy (persists after exit) and modifier mask of the latest list context-menu click */
void ui_clip_copy_text(const char *s);
unsigned ui_context_mods(void);
/* every X event, before the toolkit sees it (selections, drag and drop): 1 = used, the toolkit skips it */
void ui_event_hook(int (*fn)(XEvent *e));

/* a vertical scroll bar as the lists draw it (UI_SCROLL_W wide), for custom widgets */
#define UI_SCROLL_W 16
void ui_scrollbar(Drawable d, int x, int y, int h, int first, int visible_n, int total);
void ui_hscrollbar(Drawable d, int x, int y, int w, int first, int visible_n, int total);   /* (sideways: UiBar
                                                                                         works for it too) */
/* ...and one that works like theirs: an arrow or the track held down repeats, the thumb drags. In the custom
   widget's own units (rows, pixels): first..first + vis of total, `line` per arrow step. The widget passes its
   presses on the bar, and then the motion and the release, with `rel` measured from the bar's top.
   A widget that keeps its place somewhere else than in `first` takes it from there in `moved`: scrolling draws
   the widget at once, and again while the bar's held, with no event of the widget's in between. */
typedef struct UiBar {
	int first, vis, total, line;
	Widget *owner;   /* (redrawn as it scrolls) */
	void (*moved)(void);   /* (before it's redrawn; may be none) */
	UiWindow *win;   /* (the toolkit's, from here on) */
	int held, grab, step, ptr, page, h;
} UiBar;
void ui_bar_clamp(UiBar *b);
void ui_bar_press(UiBar *b, int rel, int h);
void ui_bar_motion(UiBar *b, int rel);
void ui_bar_release(UiBar *b);

/* the dotted rectangle round what has the keyboard (for custom widgets: drawn as the toolkit's own are) */
void ui_focus_rect(Drawable d, int x, int y, int w, int h);
void ui_draw_etched(Widget *wd, Surface *s);           /* (a custom widget that's only a groove) */
void ui_arrow_down(Drawable d, int cx, int cy, RGB c);   /* (a button's that has a menu: 7 x 4, round there) */
void ui_check_mark(Drawable d, int x, int y, RGB c);   /* (a check box's: 7 x 7) */

/* tells Deskpad to re-read its settings (deskpadctl reload, without needing deskpadctl) */
void ui_deskpad_command(const char *cmd);
/* an icon's window put into the tray (its own to draw). 0: there's none now (one that comes up says so with MANAGER) */
int ui_tray_dock(Window win);
/* Alt with the mouse is the window's own (its tools use it): Deskpad doesn't take it to move the window */
void ui_own_alt(UiWindow *uw, int on);
/* Deskpad's Help, at a topic (help/en.txt has their names) */
void ui_help(const char *topic);

#endif
